// The audio side's view of the media store: where each file's sound is, its reversed copy, its waveform.
// Waveforms are read once per file (in the background for the UI, at once for export) and cached on disk.
#pragma once
#include "audio/AudioPlan.h"
#include "audio/Waveform.h"
#include "media/MediaStore.h"
#include <QObject>
#include <mutex>

namespace er {

class SoundStore : public QObject {
    Q_OBJECT
public:
    explicit SoundStore(MediaStore& media, QObject* parent = nullptr);
    /// For AudioPlanBuilder. `wait`: read missing waveforms and reversed sound now (export).
    AudioSources sources(bool wait = false);
    const Waveform* waveform(const Uuid& asset, bool wait = false);
    /// Makes a file's reversed sound in the background (EditorModel.reverseSelection).
    void prepareReversed(const Uuid& asset);
    std::optional<std::pair<QString, double>> reversed(const Uuid& asset, bool wait = false);
    /// A file's Voice Isolation stems (the voice, everything else) and their length, if they're made; if not, they start
    /// being made (`wait`: made now, for export).
    std::optional<std::pair<std::pair<QString, QString>, double>> isolated(const Uuid& asset, bool wait = false);
    void prepareIsolated(const Uuid& asset);
    /// How far along a file's stems are (0...1), while they're being made (MediaStore.enhanceProgress).
    std::optional<double> isolationProgress(const Uuid& asset);
    /// Starts reading the waveforms of these files in the background.
    void warm(const std::vector<MediaAsset>& assets);

signals:
    void waveformReady(const QUuid& asset);
    void reversedReady(const QUuid& asset);
    void isolatedReady(const QUuid& asset);
    void isolationProgressed(const QUuid& asset);

private:
    MediaStore& media_;
    std::mutex lock_;
    std::map<Uuid, std::shared_ptr<Waveform>> waves_;
    std::set<Uuid> reading_, reversing_;
    std::map<Uuid, double> isolating_;
};

} // namespace er
