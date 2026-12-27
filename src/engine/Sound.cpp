#include "Sound.h"
#include "audio/ReverseAudio.h"
#include "audio/AudioEnhancer.h"
#include <QThreadPool>
#include <algorithm>

namespace er {

SoundStore::SoundStore(MediaStore& media, QObject* parent) : QObject(parent), media_(media) {}

AudioSources SoundStore::sources(bool wait) {
    AudioSources s;
    s.sound = [this](const Uuid& id) -> std::optional<std::pair<QString, std::pair<double, double>>> {
        auto p = media_.probe(id);
        if (!p || !p->hasAudio) return std::nullopt;
        return std::make_pair(media_.soundPath(id), std::make_pair(0.0, p->audioEnd));
    };
    s.reversed = [this, wait](const Uuid& id) { return reversed(id, wait); };
    s.isolated = [this, wait](const Uuid& id) { return isolated(id, wait); };
    s.soundID = [this](const Clip& c) { return media_.soundID(c); };
    s.peaks = [this, wait](const Clip& c, double* pps) -> std::shared_ptr<const std::vector<float>> {
        auto w = waveform(c, wait);
        if (!w) return nullptr;
        *pps = w->peaksPerSecond;
        return {w, &w->peaks};
    };
    return s;
}

std::shared_ptr<const Waveform> SoundStore::waveform(const Uuid& id, bool wait) {
    const QString path = media_.soundPath(id);
    int opened;
    {
        std::lock_guard g(lock_);
        if (auto it = waves_.find(id); it != waves_.end()) return it->second;
        if (path.isEmpty() || unreadable_.count(id)) return nullptr;
        if (!wait && !reading_.insert(id).second) return nullptr;
        opened = opened_;
    }
    auto keep = [this, id, path, opened, wait]() -> std::shared_ptr<const Waveform> {
        auto read = WaveformReader::forFile(path);
        auto wf = read ? std::make_shared<const Waveform>(std::move(*read)) : nullptr;
        std::lock_guard g(lock_);
        if (!wait) reading_.erase(id);
        if (opened != opened_) return wf;   // the file was opened again meanwhile: asked for afresh
        if (!wf) { unreadable_.insert(id); return nullptr; }
        return waves_.emplace(id, wf).first->second;
    };
    if (wait) return keep();
    QThreadPool::globalInstance()->start([this, id, keep] {
        if (keep()) QMetaObject::invokeMethod(this, [this, id] { emit waveformReady(id); }, Qt::QueuedConnection);
    });
    return nullptr;
}

std::shared_ptr<const Waveform> SoundStore::waveform(const Clip& c, bool wait) {
    if (!c.assetID) return nullptr;
    const Uuid id = media_.soundID(c);
    auto wf = waveform(id, wait);
    if (!wf || !c.playsBackwards()) return wf;
    std::lock_guard g(lock_);
    auto& r = mirrored_[id];
    if (!r) {
        Waveform m = *wf;
        for (auto* v : {&m.peaks, &m.left, &m.right, &m.rms}) std::reverse(v->begin(), v->end());
        r = std::make_shared<const Waveform>(std::move(m));
    }
    return r;
}

void SoundStore::forget(const Uuid& asset) {
    std::lock_guard g(lock_);
    ++opened_;
    // (Its other recordings too: their ids differ from the file's in two bytes, so they're found by trying each.)
    for (int n = 0; n < 32; ++n) {
        const Uuid id = soundID(asset, n);
        waves_.erase(id);
        mirrored_.erase(id);
        unreadable_.erase(id);
    }
}

bool SoundStore::hasReversed(const Uuid& asset) const {
    const QString path = media_.soundPath(asset);
    return !path.isEmpty() && ReverseAudio::existing(path);
}

std::optional<std::pair<QString, double>> SoundStore::reversed(const Uuid& asset, bool wait) {
    const QString path = media_.soundPath(asset);
    if (path.isEmpty()) return std::nullopt;
    if (auto e = ReverseAudio::existing(path)) return e;
    if (wait) return ReverseAudio::render(path);
    prepareReversed(asset);
    return std::nullopt;
}

void SoundStore::prepareReversed(const Uuid& asset) {
    const QString path = media_.soundPath(asset);
    if (path.isEmpty() || ReverseAudio::existing(path)) return;
    {
        std::lock_guard g(lock_);
        if (!reversing_.insert(asset).second) return;
    }
    QThreadPool::globalInstance()->start([this, asset, path] {
        ReverseAudio::render(path);
        {
            std::lock_guard g(lock_);
            reversing_.erase(asset);
        }
        QMetaObject::invokeMethod(this, [this, asset] { emit reversedReady(asset); }, Qt::QueuedConnection);
    });
}

std::optional<std::pair<std::pair<QString, QString>, double>> SoundStore::isolated(const Uuid& asset, bool wait) {
    const QString path = media_.soundPath(asset);
    if (path.isEmpty()) return std::nullopt;
    const auto stems = AudioEnhancer::stems(path);
    auto made = [&]() -> std::optional<std::pair<std::pair<QString, QString>, double>> {
        auto length = AudioEnhancer::length(stems);
        if (!length) return std::nullopt;
        return std::make_pair(std::make_pair(stems.voice, stems.rest), *length);
    };
    if (auto e = made()) return e;
    if (wait) {
        AudioEnhancer::render(path, stems);
        return made();
    }
    prepareIsolated(asset);
    return std::nullopt;
}

void SoundStore::prepareIsolated(const Uuid& asset) {
    const QString path = media_.soundPath(asset);
    if (path.isEmpty()) return;
    const auto stems = AudioEnhancer::stems(path);
    if (AudioEnhancer::ready(stems)) return;
    {
        std::lock_guard g(lock_);
        if (!isolating_.emplace(asset, 0.0).second) return;
    }
    emit isolationProgressed(asset);
    QThreadPool::globalInstance()->start([this, asset, path, stems] {
        double last = 0;
        AudioEnhancer::render(path, stems, [&](double p) {
            if (p - last < 0.01 && p < 1) return;
            last = p;
            {
                std::lock_guard g(lock_);
                isolating_[asset] = p;
            }
            QMetaObject::invokeMethod(this, [this, asset] { emit isolationProgressed(asset); }, Qt::QueuedConnection);
        });
        {
            std::lock_guard g(lock_);
            isolating_.erase(asset);
        }
        QMetaObject::invokeMethod(this, [this, asset] { emit isolationProgressed(asset); emit isolatedReady(asset); }, Qt::QueuedConnection);
    });
}

std::optional<double> SoundStore::isolationProgress(const Uuid& asset) {
    std::lock_guard g(lock_);
    if (auto it = isolating_.find(asset); it != isolating_.end()) return it->second;
    return std::nullopt;
}

void SoundStore::warm(const std::vector<MediaAsset>& assets) {
    for (const auto& a : assets) if (a.kind != MediaKind::image && a.hasAudio) waveform(a.id, false);
}

} // namespace er
