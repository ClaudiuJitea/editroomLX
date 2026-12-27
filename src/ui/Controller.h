// The app's wiring: the EditorModel's host (player, media, sound, dialogs), importing, the export queue,
// thumbnails, and rebuilding the player when the project changes. One per window.
#pragma once
#include "SourcePreview.h"
#include "Thumbnails.h"
#include "editor/EditorModel.h"
#include "engine/Exporter.h"
#include "audio/AudioScrubber.h"
#include "audio/Meters.h"
#include "engine/PlaybackEngine.h"
#include "engine/ScrubCache.h"
#include "engine/SceneTagStore.h"
#include "engine/Transcripts.h"
#include <QObject>

class QWidget;

namespace er {

class Controller : public QObject, public EditorHost {
    Q_OBJECT
public:
    explicit Controller(QObject* parent = nullptr);
    ~Controller() override;

    /// Held while something works on this project and waits (an AI app's tool): a tab closed meanwhile is kept until
    /// that's over, so it isn't left working on nothing.
    class Use {
    public:
        explicit Use(Controller& c) : c_(c) { ++c_.uses_; }
        ~Use() { if (--c_.uses_ == 0 && c_.closed_) c_.deleteLater(); }
        Use(const Use&) = delete;
        Use& operator=(const Use&) = delete;
    private:
        Controller& c_;
    };
    /// Its tab was closed, and it's kept for what's using it.
    bool closed() const { return closed_; }
    /// A closed tab's: gone now, or as soon as nothing uses it.
    static void letGo(std::unique_ptr<Controller> c);

    EditorModel& model() { return *model_; }
    MediaStore& media() { return media_; }
    SoundStore& sound() { return *sound_; }
    PlaybackEngine& engine() { return *engine_; }
    ExportQueue& exports() { return *exports_; }
    Thumbnails& thumbnails() { return *thumbs_; }
    /// Track and output levels, updated every frame (Meters.swift).
    const MeterState& meters() const { return meters_; }
    AudioScrubber& scrubber() { return scrubber_; }
    ScrubCache& scrubCache() { return scrubCache_; }
    /// What's said in each file (Transcripts.swift).
    Transcripts& transcripts() { return transcripts_; }
    /// The video scopes beside the viewer (its panel shows and hides them).
    VideoScopes& scopes() { return scopes_; }
    /// What each clip and photo shows (SceneTagStore).
    SceneTagStore& scenes() { return scenes_; }
    std::optional<SceneTags> sceneTags(const Uuid& asset);
    /// Studies a file for Magic in the background: a clip's best moments, or a song's beats (AnalysisWarmer, which is
    /// built on top of this; the app's wiring says). And a file changed on disk, to be studied again.
    static inline std::function<void(const QString& path, bool isImage, int orientation, bool song)> study;
    static inline std::function<void(const QString& path)> studyAgain;
    /// Downloads the scene model with its progress showing (Settings).
    void downloadSceneModel();
    /// A library item or a trimmed edge's frame, shown in the viewer over the edit.
    SourcePreview& sourcePreview() { return *sourcePreview_; }
    void setWindow(QWidget* w) { window_ = w; }

    // Tabs (Workspace.swift): only the tab in front plays, rebuilds and talks to the AI apps.
    /// Sent behind another tab: playback stops and the player lets go of its frames and sound.
    void suspend();
    /// Brought to the front again: the settings shared by all tabs are read again and the player is rebuilt.
    void resume();
    bool isBackground() const { return background_; }

    /// Imports files and folders (EditorModel.importFiles): in the background, one at a time.
    /// `then` gets the assets made, in order, once every file has been looked at (files already in the library
    /// count as theirs).
    void importFiles(const QStringList& paths, bool offerMatch = true, std::function<void(std::vector<MediaAsset>)> then = {});
    void showImportPanel();
    /// Brings the Media panel up to date with the disk: files added to linked folders come in. Run when
    /// Editroom comes back to the front, when a project opens, and from Reload Folder from Disk.
    void syncFolders(std::function<void()> then = {});
    /// Reload from Disk: opens items' files again as they are now. Clips keep their places and trims; a clip
    /// past the end of a file that got shorter is cut to fit (one undo step).
    void reloadMedia(const IdSet& ids);
    /// Items whose files are back at the same place (put back after being deleted or moved away): opened again, and
    /// their clips show them. With ids (imported again), those that are missing or whose file isn't the one that was
    /// opened; with none, every missing one not already tried as its file is now.
    void reopenReturned(const std::optional<IdSet>& ids = std::nullopt);
    /// Coming back to the front: missing files put back come back, and files changed on disk (re-exported from
    /// another app) are opened again once they've stopped changing.
    void reloadChangedMedia();
    /// Items whose file is gone, with exactly one media file of the same name (another extension) beside where it
    /// was, that nothing else in the project uses: pointed at that file, keeping their clips. Undo history is kept
    /// (the library isn't undone).
    void adoptReplacements(std::function<void()> then = {});
    /// Reload Folder from Disk: new files come in, and everything in the folder is opened again.
    void reloadFolder(const QString& folder);
    /// Points an item at a file somewhere else (Locate…); others missing from the same folder are found too.
    bool relink(const Uuid& id, const QString& path);
    /// Points a linked folder, and everything in it, at where it is now.
    void relinkFolder(const QString& from, const QString& to);
    /// Shows a file or folder in the file manager.
    static void showInFileManager(const QString& path);
    int importCount() const { return importCount_; }
    QString importError() const { return importError_; }
    void clearImportError() { importError_.clear(); }
    void setImportError(const QString& e) { importError_ = e; emit importChanged(); }

    // EditorHost
    void rebuild(const Project& p, double playhead) override;
    void seek(double t) override;
    void play(double from) override;
    void pause() override;
    double currentTime() const override;
    bool engineEmpty() const override;
    bool showScrubFrame(double t) override;
    void makeTranscript(const Uuid& asset, bool soon) override;
    bool transcriptsAvailable() const override { return Transcripts::available(); }
    bool transcriptPending(const Uuid& asset) const override;
    QString soundPath(const Uuid& sound) const override { return media_.soundPath(sound); }
    void wantTranscript(const Uuid& sound) override;
    bool offerSpeechModel() override;
    /// Downloads the speech model with its progress showing (Settings, or the offer).
    void downloadSpeechModel();
    void setLoopSpan(std::optional<Range> span) override;
    void setPlaybackRate(double rate) override;
    void setTrackLevels(const std::map<Uuid, double>& levels) override;
    std::optional<Transcript> transcript(const Uuid& sound) const override;
    Uuid soundID(const Clip& c) const override { return media_.soundID(c); }
    void prepareReversedAudio(const Uuid& asset) override;
    void scrubSound(double t) override;
    void audioScrubChanged(bool on) override;
    std::optional<double> envelopeDB(const Clip& c) const override;
    std::optional<double> peakDB(const Clip& c) const override;
    void expect(const std::vector<MediaAsset>& assets) override;
    /// Waits for the project's files to be opened, the app going on meanwhile; false if they weren't in time, or the tab
    /// was closed.
    bool finishedLoading(double seconds);
    bool loading() const override { return loading_ > 0; }
    void endSourcePreview(bool all) override;
    int alert(const QString& message, const QString& info, const QStringList& buttons) override;
    void showError(const QString& message) override;
    void locate(const Uuid& asset, bool thenOthers) override;
    void locateFolder(const Uuid& folder) override;
    QString chooseSaveFile(const QString& suggested) override;
    QString chooseProjectFile() override;

    /// Files are being dragged over the window outside the Media panel and timeline: the panel shows they'll land in it.
    bool importDropHover() const { return importDropHover_; }
    void setImportDropHover(bool on) { if (on != importDropHover_) { importDropHover_ = on; emit importDropHoverChanged(on); } }

signals:
    void importChanged();
    void importDropHoverChanged(bool on);
    void frame(const QImage& image, double time);
    /// The meters moved (emitted only when a reading changed visibly).
    void metersChanged();

private:
    void offerMatch(const MediaAsset& a);
    void syncLinkedFolders(std::function<void()> then);
    void showImported(const std::vector<MediaAsset>& assets, const std::vector<MediaFolder>& folders, const std::optional<QString>& opened);
    bool importDropHover_ = false;
    bool background_ = false;
    bool rebuildOnWake_ = false;
    bool adoptingReplacements_ = false;
    // Read by the parts below on threads of their own, so they're made first and go last (`~Controller`).
    MediaStore media_;
    ScrubCache scrubCache_;
    Transcripts transcripts_;
    VideoScopes scopes_;
    SceneTagStore scenes_;
    std::unique_ptr<SoundStore> sound_;
    std::unique_ptr<PlaybackEngine> engine_;
    std::unique_ptr<ExportQueue> exports_;
    std::unique_ptr<Thumbnails> thumbs_;
    std::unique_ptr<SourcePreview> sourcePreview_;
    std::unique_ptr<EditorModel> model_;
    QWidget* window_ = nullptr;
    int importCount_ = 0;
    QString importError_;
    QTimer tick_;
    /// Linked folders being brought in right now (kept while their files come in).
    std::set<Uuid> importingFolders_;
    std::set<QString> pendingImports_, unreadable_;
    /// Missing items' files as they were when last tried, so an unreadable one isn't tried over and over.
    std::map<Uuid, FileStamp> reopenTried_;
    bool checkingDisk_ = false;
    bool syncingFolders_ = false;
    std::pair<std::optional<MediaFolder>, bool> linkFolder(const QString& path);
    MeterState meters_;
    /// Scene tags for the project's clips and photos, made in the background (once each).
    void makeSceneTags(const Project& p);
    /// New media studied for Magic, in the background.
    void studyMedia(const Project& p);
    /// Transcripts for the project's files with sound, made in the background (once each).
    void makeTranscripts(const Project& p);
    /// The project's standard-colour videos have scrub frames made ahead (ScrubCache makes them as they're needed).
    void makeScrubFrames(const Project& p);
    void prepareScrub(double t);
    /// Projects' files being opened (`expect`).
    int loading_ = 0;
    int uses_ = 0;
    bool closed_ = false;
    AudioScrubber scrubber_;
    void tick();
    void prepareScrubber();
};

/// "30 fps", "29.97 fps" (InspectorView.fpsLabel).
QString fpsLabel(double fps);

} // namespace er
