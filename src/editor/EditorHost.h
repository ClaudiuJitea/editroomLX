// What EditorModel needs from the rest of the app: the player, the media store, transcripts and dialogs.
// The Mac's EditorModel owns these directly (PlaybackEngine, MediaStore, NSAlert); LX keeps the model
// testable without them, and the app implements this interface. Every function has a harmless default.
#pragma once
#include "model/Project.h"
#include <QStringList>

namespace er {

class EditorHost {
public:
    virtual ~EditorHost() = default;

    // Player (PlaybackEngine)
    virtual void rebuild(const Project&, double /*playhead*/) {}
    /// Shows the frame at a time, exactly (only the newest of several asked for).
    virtual void seek(double /*t*/) {}
    virtual void play(double /*from*/) {}
    virtual void pause() {}
    virtual double currentTime() const { return 0; }
    virtual bool engineEmpty() const { return false; }
    /// A frame from the made-ahead scrub frames; false when there isn't one.
    virtual bool showScrubFrame(double /*t*/) { return false; }
    virtual void endScrubFrames() {}
    /// What's looped while playing (none: nothing): the player goes round by itself, with no pause.
    virtual void setLoopSpan(std::optional<Range>) {}
    /// How fast the edit plays (Playback Speed), from the next start.
    virtual void setPlaybackRate(double /*rate*/) {}
    /// Each audio track's level (its gain; 0 when muted or another is soloed), heard at once.
    virtual void setTrackLevels(const std::map<Uuid, double>&) {}
    virtual void scrubSound(double /*t*/) {}
    /// Audio scrubbing turned on or off: the scrub mix is made (or let go) ahead of the first scrub.
    virtual void audioScrubChanged(bool /*on*/) {}

    // Media (MediaStore, Transcripts, AudioLevels)
    /// Which sound a clip plays: the recording picked for it, or the first when its file has no such one. What's below
    /// goes by these ids.
    virtual Uuid soundID(const Clip& c) const { return c.soundID().value_or(Uuid()); }
    virtual std::optional<Transcript> transcript(const Uuid& /*sound*/) const { return std::nullopt; }
    virtual void makeTranscript(const Uuid& /*asset*/, bool /*soon*/) {}
    virtual bool transcriptsAvailable() const { return true; }
    /// Captions or a transcript are wanted and the speech model isn't here: offers to download it. True when the
    /// download has started (captions then wait for it).
    virtual bool offerSpeechModel() { return false; }
    /// A file's transcript is queued or being made.
    virtual bool transcriptPending(const Uuid& /*asset*/) const { return false; }
    /// Where a sound is on this computer (its file, and which recording of it); empty until its file has been opened.
    virtual QString soundPath(const Uuid& /*sound*/) const { return {}; }
    /// A recording past the first that something captioned plays: heard once, soon, if it hasn't been.
    virtual void wantTranscript(const Uuid& /*sound*/) {}
    virtual void prepareReversedAudio(const Uuid& /*asset*/) {}
    virtual std::optional<double> envelopeDB(const Clip&) const { return std::nullopt; }
    virtual std::optional<double> peakDB(const Clip&) const { return std::nullopt; }
    virtual void expect(const std::vector<MediaAsset>&) {}
    /// The media of a project just opened is still being found and read.
    virtual bool loading() const { return false; }
    /// Something else is to be shown than what's hovered over in Media (`all`: whatever the viewer shows of a file).
    virtual void endSourcePreview(bool /*all*/) {}

    // Dialogs (EditroomAlert): the index of the button pressed, buttons in the Mac's order.
    virtual int alert(const QString& /*message*/, const QString& /*info*/, const QStringList& buttons) {
        return buttons.isEmpty() ? 0 : 0;
    }
    virtual void showError(const QString&) {}
    /// Asks where a missing item's file is (`thenOthers`: keep asking for whatever is still missing after).
    virtual void locate(const Uuid& /*asset*/, bool /*thenOthers*/) {}
    /// Asks where a linked folder that's gone missing is now.
    virtual void locateFolder(const Uuid& /*folder*/) {}
    virtual QString chooseSaveFile(const QString& /*suggestedName*/) { return {}; }
    virtual QString chooseProjectFile() { return {}; }
};

} // namespace er
