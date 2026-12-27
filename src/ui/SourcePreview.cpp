#include "SourcePreview.h"
#include "Thumbnails.h"
#include "media/Decoder.h"
#include "media/Stills.h"
#include <QBuffer>
#include <QCoreApplication>
#include <QPointer>
#include <algorithm>
#include <cmath>

namespace er {

// MARK: ScrubStrips

namespace { qint64 stripKey(double time) { return qint64(std::llround(time * 60000)); } }

QImage ScrubStrips::image(const QString& source, double time) {
    QByteArray data;
    {
        std::lock_guard g(lock_);
        if (source_ != source) return {};
        const qint64 key = stripKey(time);
        auto it = std::find_if(frames_.begin(), frames_.end(), [&](const Kept& k) { return k.key == key; });
        if (it == frames_.end()) return {};
        frames_.splice(frames_.end(), frames_, it);
        data = it->data;
    }
    return QImage::fromData(data, "JPEG");
}

void ScrubStrips::remember(const QImage& frame, const QString& source, double time) {
    QByteArray data;
    QBuffer b(&data);
    b.open(QIODevice::WriteOnly);
    if (!frame.convertToFormat(QImage::Format_RGB888).save(&b, "JPEG", 85)) return;
    std::lock_guard g(lock_);
    if (source_ != source) {
        source_ = source;
        frames_.clear();
        cost_ = 0;
    }
    const qint64 key = stripKey(time);
    for (auto it = frames_.begin(); it != frames_.end(); ++it)
        if (it->key == key) { cost_ -= it->data.size(); frames_.erase(it); break; }
    cost_ += data.size();
    frames_.push_back({key, data});
    while (frames_.size() > countLimit || cost_ > totalCostLimit) { cost_ -= frames_.front().data.size(); frames_.pop_front(); }
}

// MARK: SourcePreview

SourcePreview::SourcePreview(MediaStore& media, QObject* parent) : QObject(parent), media_(media) { pool_.setMaxThreadCount(2); }

SourcePreview::~SourcePreview() {
    for (auto& f : files_) f.wanted = 0;
    pool_.waitForDone();
}

void SourcePreview::hover(const MediaAsset& asset, double time, const Uuid& owner, Thumbnail thumbnail) {
    if (hoverOwner_ != owner || !latest_ || latest_->asset.id != asset.id) {
        endFetch();
        hoverOwner_ = owner;
    }
    if (latest_) {
        if (latest_->time == time) return;
        const int step = time > latest_->time ? 1 : -1;
        if (direction_ != 0 && step != direction_) {
            // A late frame travelling in the old direction would make the picture jump back.
            readers_ = {0, 0};
            pending_.reset();
        }
        direction_ = step;
    }
    // Crossing many seconds per event needs individual pictures. Only warm whole pages while exploring a nearby stretch
    // of the recording.
    const bool nearby = latest_ && std::abs(latest_->time - time) < 0.5;
    const Request request{++sequence_, asset, time, QString(), std::move(thumbnail), nearby, false};
    latest_ = request;
    // File reads can take longer than a display tick. A superseded frame may advance a moving preview, but must never
    // flash after the pointer stops.
    if (auto p = std::exchange(pending_, std::nullopt)) present(p->first, p->second);
    fetch(request);
}

void SourcePreview::endHover(const std::optional<Uuid>& owner) {
    if (!hoverOwner_ || (owner && *owner != *hoverOwner_)) return;
    clear();
}

void SourcePreview::show(const MediaAsset& asset, double time, const QString& note, bool backwards) {
    if (hoverOwner_ || !latest_ || latest_->asset.id != asset.id || latest_->note != note) endFetch();
    else if (latest_->time == time && latest_->backwards == backwards) return;
    const Request request{++sequence_, asset, time, note, {}, true, backwards};
    latest_ = request;
    fetch(request);
}

void SourcePreview::present(const Request& request, const QImage& image) {
    current_ = Current{request.asset, request.time, image, request.note};
    if (request.thumbnail) request.thumbnail(image);
    emit changed();
}

void SourcePreview::fetch(const Request& request) {
    if (request.sequence <= completed_ || readers_[0] == request.sequence || readers_[1] == request.sequence) return;
    const int slot = readers_[0] == 0 ? 0 : readers_[1] == 0 ? 1 : -1;
    if (slot < 0) return;
    readers_[size_t(slot)] = request.sequence;
    QPointer<SourcePreview> self(this);
    Reply reply = [self, request, slot](const QImage& image) { if (self) self->complete(request, slot, image); };
    if (read) read(request.asset, request.time, slot, std::move(reply));
    else readFile(request, slot, std::move(reply));
}

void SourcePreview::complete(const Request& request, int slot, const QImage& image) {
    if (readers_[size_t(slot)] != request.sequence) return;
    readers_[size_t(slot)] = 0;
    if (!latest_ || request.sequence <= completed_) return;
    completed_ = request.sequence;
    if (latest_->sequence == request.sequence) {
        pending_.reset();
        if (!image.isNull()) present(request, image);
        else latest_.reset();
        return;
    }
    if (!image.isNull()) {
        if (request.note.isEmpty()) pending_ = std::make_pair(request, image);
        else present(request, image);
    }
    fetch(Request(*latest_));
}

/// The made-ahead frame, one the pointer has been over before, or the file's own, in that order.
void SourcePreview::readFile(const Request& request, int slot, Reply reply) {
    const MediaAsset asset = request.asset;
    const QString path = media_.readPath(asset);
    const MediaRuntime* rt = media_.runtime(asset.id);
    if (!rt) { QMetaObject::invokeMethod(this, [reply] { reply(QImage()); }, Qt::QueuedConnection); return; }
    const SourceColor color = rt->color;
    const int orientation = rt->orientation;
    // Transparent and wide-gamut sources must keep their original rendering.
    const bool strips = color == SourceColor::standard && !rt->hasAlpha && request.note.isEmpty();
    // Another file at the same place isn't the same pictures.
    const QString source = asset.id.toString() + path + QString::number(reinterpret_cast<quintptr>(rt));
    files_[size_t(slot)].wanted = request.sequence;
    pool_.start([this, asset, path, color, orientation, strips, source, slot, reply, sequence = request.sequence, time = request.time,
                 backwards = request.backwards, prefetch = request.prefetch] {
        Reader& file = files_[size_t(slot)];
        QImage img, keep;
        {
            std::lock_guard g(file.lock);
            // Not if something newer has been asked of this reader while it waited.
            if (file.wanted == sequence) {
                if (asset.kind == MediaKind::image) {
                    if (auto s = Stills::load(path, 1920)) img = *s;
                } else {
                    if (quick) if (auto q = quick(asset.id, time, backwards, prefetch)) img = *q;
                    if (img.isNull() && strips) img = strips_.image(source, time);
                    if (img.isNull()) {
                        if (!file.decoder || file.path != path) {
                            file.decoder = std::shared_ptr<VideoDecoder>(VideoDecoder::open(path).release());
                            file.path = path;
                        }
                        if (file.decoder) if (auto f = file.decoder->frameAt(time)) {
                            f->orientation = orientation;
                            img = Thumbnails::fit(*f, color, 1920);
                            if (strips && !prefetch) keep = img;
                        }
                    }
                }
            }
        }
        QMetaObject::invokeMethod(this, [reply, img] { reply(img); }, Qt::QueuedConnection);
        if (!keep.isNull()) strips_.remember(keep, source, time);
    });
}

void SourcePreview::endFetch() {
    waitingForTimelineFrame_ = false;
    readers_ = {0, 0};
    latest_.reset();
    pending_.reset();
    direction_ = 0;
    hoverOwner_.reset();
}

void SourcePreview::endTrim(bool playing) {
    if (!playing || !current_ || current_->note.isEmpty() || current_->image.isNull()) { clear(); return; }
    endFetch();
    waitingForTimelineFrame_ = true;
}

void SourcePreview::clear() {
    endFetch();
    if (!current_) return;
    current_.reset();
    emit changed();
}

} // namespace er
