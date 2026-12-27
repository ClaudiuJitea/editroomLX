// Exporter and ExportQueue (Exporter.swift). One export at a time in the background, each a snapshot of
// the project when it was added; the loudness target measures the mix first; reversed sound is made
// first; progress, cancel, and finished items tidying themselves away after 12 s.
//
// Each frame: the plan's FrameJob (decoded frames waited for), composited on the GPU (or the CPU) and
// packed to NV12 in the same submit, read back once and handed to the encoder.
#pragma once
#include "ExportSettings.h"
#include "Sound.h"
#include "rendering/GpuRenderer.h"
#include <QDateTime>
#include <QObject>
#include <QTimer>
#include <atomic>
#include <thread>

namespace er {

struct ExportResult {
    bool ok = false;
    bool cancelled = false;
    QString error;
    QString encoder;
    QString renderer;
    QString decode;
    double seconds = 0;
    long long frames = 0;
    /// The finished file's loudness (LUFS), when the export had a loudness target.
    std::optional<double> reachedLUFS;
    /// Its true peak (dBTP), measured with it.
    std::optional<double> reachedPeak;
};

/// Runs one export (blocking). `progress` gets 0…1; `cancel` is checked every frame. `aliveAt` is set (steadyMs) with
/// every frame and stretch of sound done, and is 0 while nothing should be expected (getting ready, finishing the file).
ExportResult runExport(const Project& whole, MediaStore& media, SoundStore& sound, GpuRenderer* gpu,
                       const ExportSettings& settings, const QString& path,
                       const std::function<void(double)>& progress, const std::atomic<bool>& cancel,
                       std::atomic<qint64>* aliveAt = nullptr);
/// Milliseconds that only go up, whatever the clock is set to.
qint64 steadyMs();

class ExportQueue : public QObject {
    Q_OBJECT
public:
    enum class Status { waiting, running, done, failed, cancelled };
    struct Item {
        Uuid id = newUuid();
        QString path;
        Project project;
        ExportSettings settings;
        Status status = Status::waiting;
        QString message;
        /// The finished file's loudness, when it had a target.
        std::optional<double> reached;
        std::optional<double> reachedPeak;
        QString name() const;
        /// "−14.0 LUFS", and the target when it was missed by more than a little (on near-silent sound, say).
        std::optional<QString> loudnessNote() const;
    };

    ExportQueue(MediaStore& media, SoundStore& sound, QObject* parent = nullptr);
    ~ExportQueue() override;

    void add(const Project& project, const ExportSettings& settings, const QString& path);
    void cancel(const Uuid& id);
    void clearFinished();
    const std::vector<Item>& items() const { return items_; }
    const Item* current() const;
    int waiting() const;
    bool isBusy() const;
    double progress() const { return progress_; }
    /// Seconds left on the current export, once there's enough progress to guess.
    std::optional<double> timeLeft() const;
    /// Set while the list is open, so finished items don't vanish from under the mouse.
    void setHoldOpen(bool hold);
    /// How long without a sign of life is a stall, and then how long the export has to stop by itself (seconds; tests).
    void setPatience(double stall, double stop, int checkEveryMs);

signals:
    void changed();
    void finished(const QString& path, bool ok, const QString& message);

private:
    void startNext();
    void scheduleClear();
    MediaStore& media_;
    SoundStore& sound_;
    /// What a running export and the queue tell each other. The export's own: one left behind keeps it.
    struct Run {
        std::atomic<bool> cancel{false};
        std::atomic<qint64> aliveAt{0};
        bool stalled = false;
        qint64 stalledAt = 0;
        QString stalledMessage() const;
    };
    void watch();
    void over(Uuid id, std::shared_ptr<Run> run, ExportResult res);
    std::shared_ptr<GpuRenderer> gpu_;
    bool gpuTried_ = false;
    std::vector<Item> items_;
    double progress_ = 0;
    QDateTime startedAt_;
    std::thread worker_;
    std::shared_ptr<Run> run_;
    /// Exports that were stuck and had to be left: they end when (if) what they're waiting for answers.
    std::vector<std::thread> left_;
    double stallAfter_ = 90, stopWithin_ = 5;
    QTimer clearTimer_;
    bool holdOpen_ = false;
    /// Notices an export that has stopped moving (an encoder that stopped answering), so it never hangs forever.
    QTimer watchdog_;
};

} // namespace er
