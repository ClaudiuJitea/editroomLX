// ExportSheet.swift: on the left Filename, Location, Range, Format, Resolution, Shape, Codec, Quality and Audio; on
// the right a preview of what's exported (played with its own player, scrubbed along the bottom, the window an
// export to another shape keeps dragged into place) and what it comes to (size, frame rate, about how big the file
// is), or for FCPXML a summary of the timeline; Cancel and Export. The export joins the queue and runs in the
// background.
#pragma once
#include "Controller.h"
#include <QDialog>
#include <QElapsedTimer>
#include <QImage>
#include <QTimer>
#include <memory>

class QLabel;
class QLineEdit;
class QVBoxLayout;
class QPushButton;

namespace er {

class PlaybackEngine;
class ExportPreviewBox;

/// A small independent player for the export sheet (PreviewPlayer), so the timeline can be watched before exporting.
class ExportPreviewPlayer : public QObject {
    Q_OBJECT
public:
    ExportPreviewPlayer(Controller& c, QObject* parent = nullptr);
    ~ExportPreviewPlayer() override;
    /// Builds the player for `p` (the whole timeline, or the in/out range moved to start at zero), opening on the
    /// frame under the playhead.
    void load(const Project& p);
    void toggle();
    void pause();
    /// Jumps to a point (0…1 of the timeline), carrying on playing if it was.
    void seek(double fraction);
    void stop();
    bool isPlaying() const { return playing_; }
    bool isReady() const { return ready_; }
    /// Where playback is, 0…1 of the timeline.
    double progress() const { return progress_; }
    const QImage& frame() const { return frame_; }
signals:
    void changed();
private:
    Controller& c_;
    std::unique_ptr<PlaybackEngine> engine_;
    QTimer clock_;
    QImage frame_;
    double duration_ = 0;
    double progress_ = 0;
    bool playing_ = false;
    bool ready_ = false;
};

class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(Controller& c, QWidget* parent = nullptr);
    ~ExportDialog() override;
    static const std::vector<std::pair<QString, std::optional<double>>>& loudnessTargets();
    static QString loudnessLabel(std::optional<double> v);
    static QString rangeLength(double s);
    /// "~18 MB", "~1.2 GB": what the file comes to, about.
    static QString estimatedSize(const ExportSettings& settings, const Project& p);
    /// The Resolution menu: Source and the four heights, each with the size it comes out at.
    static std::vector<std::pair<QString, std::optional<int>>> heights(const ExportSettings& settings, const Project& p);
    static constexpr int previewWidth = 388;
    static constexpr int fieldHeight = 28;
    const ExportSettings& settings() const { return settings_; }
    QString folder() const { return folder_; }
    void reject() override;
private:
    void buildForm();
    void refreshSummary();
    void reloadPreview();
    void chooseFolder();
    void start();
    QWidget* row(const QString& title, QWidget* field);
    Controller& c_;
    ExportSettings settings_;
    QString name_, folder_;
    QWidget* formHost_ = nullptr;
    QVBoxLayout* form_ = nullptr;
    QLineEdit* nameField_ = nullptr;
    QLabel* ext_ = nullptr;
    ExportPreviewBox* preview_ = nullptr;
    QWidget* xmlBox_ = nullptr;
    QWidget* stats_ = nullptr;
    QLabel* failure_ = nullptr;
    QPushButton* exportButton_ = nullptr;
    std::unique_ptr<ExportPreviewPlayer> player_;
};

} // namespace er
