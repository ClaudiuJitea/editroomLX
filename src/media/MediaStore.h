// MediaStore.swift: the files a project uses, opened. Import (probe), stills, the frame caches every
// video layer is drawn from, "changed on disk" by size and date, and "offline" only after loading has
// finished. It is the renderer's MediaInfo.
#pragma once
#include "ChunkCache.h"
#include "Decoder.h"
#include "rendering/RenderPlan.h"
#include <QDateTime>
#include <QObject>
#include <mutex>

namespace er {

struct FileStamp {
    qint64 size = 0;
    QDateTime date;
    /// The file's identity on its disk (its inode): a file replaced by another of the same name (a rotated copy,
    /// say, that kept its size and date) is a different file.
    quint64 number = 0;
    static std::optional<FileStamp> of(const QString& path);
    /// The file's number on its disk, 0 when it can't be read.
    static quint64 fileNumber(const QString& path);
    bool operator==(const FileStamp& o) const { return size == o.size && date == o.date && number == o.number; }
};

class MediaStore : public QObject, public MediaInfo {
    Q_OBJECT
public:
    explicit MediaStore(QObject* parent = nullptr);
    ~MediaStore() override;

    /// Reads a file and describes it as a library item (blocking: call off the main thread for big
    /// files). `replacing` keeps an existing item's id and name and refuses a different kind.
    std::optional<MediaAsset> importFile(const QString& path, const MediaAsset* replacing = nullptr);
    /// Opens the files of a project that was just loaded (blocking).
    void restore(const std::vector<MediaAsset>& assets);
    void expect(const std::vector<MediaAsset>& assets);
    void forget(const Uuid& id);

    bool isOffline(const MediaAsset& a) const;
    bool looksOffline(const MediaAsset& a) const;
    std::map<Uuid, FileStamp> changedOnDisk(const std::vector<MediaAsset>& assets) const;

    // MediaInfo
    const MediaRuntime* runtime(const Uuid& asset) const override;
    /// The same, kept for as long as it's held: for other threads, where a file could be let go of or read again meanwhile.
    std::shared_ptr<const MediaRuntime> runtimeHeld(const Uuid& asset) const;
    using MediaInfo::transcript;
    std::optional<Transcript> transcript(const Uuid& sound) const override;
    Uuid soundID(const Clip& c) const override;
    void setTranscripts(std::function<std::optional<Transcript>(const QString& path)> f) { transcripts_ = std::move(f); }

    /// The frame for a plan's video layer at a file time (ChunkCache), no bigger than `limit`. `ahead`: what plays next is
    /// decoded too. `cancelled`: asked while it waits, whether the frame's still wanted.
    std::optional<VideoFrame> frame(const PlanLayer& layer, double sourceTime, int limit, bool ahead = true, const std::function<bool()>& cancelled = {});
    /// Has the frame ready soon: a cut or a loop's start is coming up.
    void prepare(const PlanLayer& layer, double sourceTime, int limit);
    FrameProvider provider(int limit, bool ahead = true, std::function<bool()> cancelled = {});

    /// The path a library item reads from (its converted copy when the Mac made one and it's here).
    QString readPath(const MediaAsset& a) const;
    QString decodePath(const Uuid& asset) const;
    /// Where a sound is read from (a SoundPath): a library item's id, or one of its other recordings'.
    QString soundPath(const Uuid& sound) const;
    QString soundPath(const Clip& c) const { return soundPath(soundID(c)); }
    /// A file as it was opened; for a recording's id, with that recording as its sound.
    std::optional<ProbeResult> probe(const Uuid& sound) const;
    /// Which recording a clip of this file plays: the first when the file has no such one.
    int recording(const Clip& c) const;
    /// A video's frames, for an export: kept by it, whatever happens to the file's entry here meanwhile.
    std::shared_ptr<ChunkCache> frames(const Uuid& asset) const;

signals:
    void visualChanged();
    void stillLoaded();

private:
    void adopt(const MediaAsset& a, const ProbeResult& probe);
    void loadStill(const MediaAsset& a);
    struct Entry {
        MediaRuntime runtime;
        std::optional<ProbeResult> probe;
        std::shared_ptr<ChunkCache> frames;
        QString path;
        bool hasAudio = false;
    };
    mutable std::mutex lock_;
    /// The entry a sound's id belongs to, and which of its recordings it is (`lock_` held).
    std::pair<std::shared_ptr<Entry>, int> sound(const Uuid& id) const;
    std::map<Uuid, std::shared_ptr<Entry>> entries_;
    /// The other recordings' ids, for files with more than one.
    std::map<Uuid, std::pair<Uuid, int>> others_;
    std::map<Uuid, FileStamp> stamps_;
    std::set<Uuid> opening_;
    std::function<std::optional<Transcript>(const QString&)> transcripts_;
};

} // namespace er
