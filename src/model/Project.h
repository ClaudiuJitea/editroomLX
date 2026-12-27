// Project.swift (+ the Clip extensions in SpeedRamp.swift, the Project extensions in Captions.swift and
// MediaFolders.swift), ported literally. Swift `Set<UUID>` → std::set, `[UUID: Clip]` → std::map.
#pragma once
#include "ColorGrade.h"
#include "Effects.h"
#include "SpeedRamp.h"
#include "Types.h"
#include "ZoomMove.h"
#include <functional>
#include <map>
#include <set>

namespace er {

using IdSet = std::set<Uuid>;

struct Track {
    Uuid id = newUuid();
    TrackKind kind = TrackKind::video;
    bool hidden = false;
    bool muted = false;
    double gainDB = 0;
    /// Audio only: while any track is soloed, only soloed tracks are heard.
    bool solo = false;
    /// A locked track's clips can't be selected, moved, trimmed or cut.
    bool locked = false;
    /// Audio only: this track is turned down while the named track has sound, such as music under a voice.
    std::optional<Uuid> duckUnder;
    double duckDB = -12;
    /// What the person calls this track, shown in its header next to V1/A1; nil (or empty) is unnamed.
    std::optional<QString> name;
    Extra extra;

    Track() = default;
    explicit Track(TrackKind k) : kind(k) {}
    /// Names the track, without spaces round the name; a blank one leaves it unnamed.
    void rename(const QString& newName) {
        const QString t = newName.trimmed();
        if (t.isEmpty()) name.reset(); else name = t;
    }
    bool operator==(const Track&) const = default;
};

struct TextStyle {
    QString string = QStringLiteral("Text");
    /// Font family; empty means the system font. New titles start in Helvetica (older ones keep what they had).
    QString fontName = QStringLiteral("Helvetica");
    bool bold = true;
    /// Point size relative to a 1080px tall frame.
    double size = 110;
    RGBA color = RGBA::white();
    double x = 0.5, y = 0.5;
    /// An outline round the letters; nil until one is set (older projects have none).
    std::optional<TextOutline> outline;
    /// A soft shadow under the letters; nil until one is set.
    std::optional<TextShadow> shadow;
    /// Space added between letters, as a percentage of the type size (negative draws them closer), on top of the
    /// font's own kerning; nil is the font's own spacing.
    std::optional<double> tracking;
    Extra extra;
    bool showsOutline() const { return outline && outline->on && outline->width > 0; }
    bool showsShadow() const { return shadow && shadow->on; }
    bool operator==(const TextStyle&) const = default;
};

struct Transition {
    TransitionKind kind = TransitionKind::dissolve;
    /// Seconds; may be shortened to what the clips allow.
    double duration = 0.5;
    Extra extra;
    bool operator==(const Transition&) const = default;
};

/// A stretch of time over which a clip is brought in or taken out by a transition.
struct TransitionEdge {
    double start = 0, end = 0;
    TransitionKind kind = TransitionKind::dissolve;
    double progress(double t) const;
    bool operator==(const TransitionEdge&) const = default;
};

/// How transitions change the way one clip is drawn: shown for longer, brought in, or taken out.
struct TransitionPlan {
    /// Seconds shown before the clip's start, from media before its in point.
    double leadIn = 0.0;
    /// Seconds shown after its end, from media after its out point.
    double tailOut = 0.0;
    std::optional<TransitionEdge> reveal;
    std::optional<TransitionEdge> conceal;
    bool operator==(const TransitionPlan&) const = default;
};

/// A clip's sound under its picture's transitions: played on before its start or after its end, and faded over them.
struct AudioCrossfade {
    struct Fade { double start = 0, end = 0; bool power = false; bool operator==(const Fade&) const = default; };
    double leadIn = 0.0;
    double tailOut = 0.0;
    /// Timeline stretches; `power` is an equal-power curve (two sounds crossing), otherwise a plain fade.
    std::optional<Fade> fadeIn;
    std::optional<Fade> fadeOut;
    bool isNone() const { return !fadeIn && !fadeOut; }
    /// 0...1 at a time on the timeline.
    double gain(double t) const;
    bool operator==(const AudioCrossfade&) const = default;
};

/// The id a file's recording goes by: the file's own for the first (MediaRuntime.soundID).
Uuid soundID(const Uuid& file, int recording);

/// The footage a reversed clip was made from.
struct ReverseSource {
    Uuid assetID;
    double sourceStart = 0;
    Extra extra;
    bool operator==(const ReverseSource&) const = default;
};

struct Clip {
    Uuid id = newUuid();
    Uuid trackID;
    ClipKind kind = ClipKind::video;
    std::optional<Uuid> assetID;
    double start = 0;
    double duration = 0;
    double sourceStart = 0;
    double speed = 1;
    double fadeIn = 0;
    double fadeOut = 0;
    std::optional<FadeCurve> fadeInCurve;
    std::optional<FadeCurve> fadeOutCurve;
    double gainDB = 0;
    std::optional<Uuid> linkID;
    RGBA color = {0.16, 0.16, 0.2, 1, {}};
    TextStyle text;
    /// Colour correction for visual clips; nil means untouched.
    std::optional<ColorGrade> grade;
    /// Size and placement for video, image and solid clips; nil means fitted to the frame.
    std::optional<ClipTransform> transform;
    /// A transition into this clip from the clip that ends where it starts, on the same track.
    std::optional<Transition> transitionIn;
    /// A freeze frame: shows the single frame at `sourceStart` for its whole length.
    std::optional<bool> freeze;
    /// Set on a reversed clip: where its footage came from, so reversing again restores it.
    std::optional<ReverseSource> reversedFrom;
    /// Plays its source backwards. Source time `s` is time `length - s` in the file.
    std::optional<bool> reversed;
    /// The speed changing across the clip; nil plays at `speed` throughout.
    std::optional<SpeedRamp> ramp;
    /// A sound clip whose speech shows on the caption track.
    std::optional<bool> captioned;
    /// Effects added to a video, photo or solid (Add effect in the Inspector); nil until added.
    std::optional<ClipMask> mask;
    std::optional<ChromaKey> greenScreen;
    std::optional<TextShadow> dropShadow;
    std::optional<HueSaturation> hueSaturation;
    std::optional<LevelsAdjust> levels;
    std::optional<FilmGrain> grain;
    /// How the picture combines with what's under it (Blend in the Inspector); nil is Normal at full opacity.
    std::optional<ClipBlend> blend;
    /// Voice Isolation, on a sound clip.
    std::optional<VoiceIsolation> voiceIsolation;
    /// An equalizer, on a sound clip.
    std::optional<Equalizer> eq;
    /// Which of its file's recordings a sound clip plays, counting from 0 (a camera's mic and a clip-on one, say);
    /// nil is the first.
    std::optional<int> recording;
    Extra extra;

    Clip() = default;
    /// Swift's memberwise `Clip(trackID:kind:start:duration:)`, with the common trailing options.
    Clip(Uuid track, ClipKind k, double s, double d, double srcStart = 0, double spd = 1)
        : trackID(track), kind(k), start(s), duration(d), sourceStart(srcStart), speed(spd) {}

    bool isFreeze() const { return freeze == true; }
    bool playsBackwards() const { return reversed == true; }
    /// Reversed either way: playing backwards, or (in older projects) using a reversed copy of a file.
    bool isReversed() const { return playsBackwards() || reversedFrom.has_value(); }
    /// Plays through its source over time (so speed and source limits apply); a freeze frame doesn't.
    bool playsSource() const { return usesSource(kind) && !isFreeze(); }
    /// Clips that can be scaled and moved in the frame (text has its own placement).
    bool isTransformable() const { return kind == ClipKind::video || kind == ClipKind::image || kind == ClipKind::solid; }
    double end() const { return start + duration; }
    /// What a clip's sound is known by: its file, or for a recording past the first, an id of that recording's own.
    std::optional<Uuid> soundID() const { return assetID ? std::optional<Uuid>(er::soundID(*assetID, recording.value_or(0))) : std::nullopt; }

    /// Level from the fades at a time on the timeline, 0...1.
    double fadeGain(double t) const;
    FadeCurve inCurve() const { return fadeInCurve.value_or(FadeCurve::linear); }
    FadeCurve outCurve() const { return fadeOutCurve.value_or(FadeCurve::linear); }
    void clampFades();
    void trimHead(double t);
    void trimTail(double t);

    // SpeedRamp.swift extension
    bool isRamped() const { return ramp.has_value() && playsSource(); }
    double speedAtSource(double s) const;
    /// The footage showing at timeline time `t` (any time, before or after the clip too).
    double sourceTime(double t) const;
    /// Footage the clip covers.
    double sourceLength() const;
    /// Timeline seconds to play footage from `s0` to `s1`.
    double timelineSpan(double s0, double s1) const;
    std::pair<double, double> speedRange() const;
    /// Changes how it plays while keeping the same footage: its length follows.
    void retime(const std::function<double(double)>& snap, double minimum, const std::function<void(Clip&)>& change);

    bool operator==(const Clip&) const = default;
};

/// Which footage a clip shows at each moment, for the renderer.
struct SourceClock {
    double start = 0, sourceStart = 0, speed = 1;
    std::optional<SpeedRamp> ramp;
    explicit SourceClock(const Clip& clip);
    double source(double t) const;
};

struct MediaAsset {
    Uuid id = newUuid();
    QString path;
    /// `path` as seen from the project file's folder, written on save.
    std::optional<QString> relativePath;
    /// Set by the Mac when the original had to be converted to something AVFoundation can decode.
    /// LX never writes it for new imports; it is kept from Mac projects.
    std::optional<QString> playablePath;
    QString name;
    MediaKind kind = MediaKind::video;
    double duration = 0;
    int width = 0;
    int height = 0;
    double fps = 0;
    bool hasAudio = false;
    /// macOS bookmark data. LX can't resolve it; it is kept and written back untouched.
    std::optional<QByteArray> bookmark;
    Extra extra;
    bool operator==(const MediaAsset&) const = default;
};

namespace TrackToken {
/// Placeholder track ids used while a drag targets a track that doesn't exist yet.
Uuid newVideo();
Uuid newAudio();
} // namespace TrackToken

struct CaptionBlock;

struct Range { double start = 0, end = 0; bool operator==(const Range&) const = default; };
struct TransitionSpan { double start = 0, end = 0; bool fromHead = false; };

struct Project {
    int width = 1920;
    int height = 1080;
    double fps = 30;
    /// HDR (HLG, Rec.2020, 10-bit): HDR footage keeps its range in the viewer and the export, SDR sits at
    /// standard white within it. Nil is SDR (Rec.709), as every project was before.
    std::optional<bool> hdr;
    bool isHDR() const { return hdr == true; }
    bool settingsLocked = false;
    /// Index 0 is the bottom-most video track (V1).
    std::vector<Track> videoTracks{Track(TrackKind::video), Track(TrackKind::video)};
    /// Index 0 is the top-most audio track (A1).
    std::vector<Track> audioTracks{Track(TrackKind::audio), Track(TrackKind::audio)};
    std::vector<Clip> clips;
    std::vector<MediaAsset> assets;
    /// Remembered so repeat exports don't ask again.
    std::optional<QString> exportName;
    std::optional<QString> exportDir;
    /// Named points on the timeline (optional so older projects open).
    std::optional<std::vector<Marker>> markers;
    /// The in/out range, set with I and O. Either can be set alone.
    std::optional<double> inPoint;
    std::optional<double> outPoint;
    /// Prompts sent with Magic in this project, newest first.
    std::optional<std::vector<MagicHistoryEntry>> magicHistory;
    /// The caption track, when there is one.
    std::optional<CaptionTrack> captions;
    /// Words fixed or left out on captions, by file.
    std::optional<std::map<Uuid, std::vector<CaptionFix>>> captionFixes;
    /// Folders on disk brought in whole, which the Media panel mirrors.
    std::optional<std::vector<MediaFolder>> folders;
    /// Files (or whole folders) in those folders taken out of the project.
    std::optional<std::vector<QString>> hiddenMedia;
    Extra extra;

    bool operator==(const Project&) const = default;

    static constexpr double minClip = 1.0 / 60.0;

    double duration() const;
    double aspect() const { return double(width) / double(std::max(1, height)); }
    double snapFrame(double t) const;

    const MediaAsset* asset(const std::optional<Uuid>& id) const;
    const Clip* clip(const Uuid& id) const;
    const Track* track(const Uuid& id) const;
    bool isLocked(const Uuid& trackID) const;
    /// Drops clips on locked tracks.
    IdSet unlocked(const IdSet& ids) const;
    /// Whether an audio track is heard, taking mute and solo into account.
    bool isAudible(const Track& track) const;
    /// An equalizer changes the sound of some clip.
    bool usesEqualizer() const;
    /// The equalizers that change the sound, by audio track, in timeline order.
    std::map<Uuid, std::vector<EqualizerSpan>> equalizerSpans() const;
    /// Each audio track's level as the player applies it: its gain, or 0 when it isn't heard (muted, or another soloed).
    std::map<Uuid, double> trackLevels() const;
    /// The sound that goes with a clip: its own, or for a picture, the sound of the same file linked to it.
    Clip sound(const Clip& c) const;
    std::optional<size_t> index(const Uuid& id) const;
    const std::vector<Track>& tracks(TrackKind kind) const { return kind == TrackKind::video ? videoTracks : audioTracks; }
    std::optional<size_t> trackIndex(const Uuid& id, TrackKind kind) const;
    QString name(const Clip& clip) const;
    /// Expands a set of clip ids to include everything linked to them.
    IdSet linked(const IdSet& ids) const;
    std::optional<double> sourceLimit(const Clip& clip) const;
    std::vector<Marker> markerList() const;
    /// The in/out range, if one is set and longer than a frame.
    std::optional<Range> playRange() const;
    /// Just the in/out range, moved to start at zero.
    Project cropped(Range range) const;
    std::vector<double> snapTargets(const IdSet& excluding) const;
    /// Sorted, de-duplicated edit points for playhead jumping.
    std::vector<double> editPoints() const;
    /// Allowed delta range for dragging a clip edge.
    std::pair<double, double> trimLimits(const Clip& c, bool left, const IdSet& excluding) const;
    std::optional<Uuid> freeTrack(TrackKind kind, double start, double duration) const;
    std::optional<std::pair<Uuid, double>> firstFreeVideoSpot(double time, double duration) const;

    // Mutations
    Uuid addTrack(TrackKind kind);
    void removeTrack(const Uuid& id);
    void updateTrack(const Uuid& id, const std::function<void(Track&)>& body);
    void materializeTokens();
    void resolveOverlaps(const IdSet& keeping);
    IdSet split(const IdSet& ids, double t);
    bool canJoin(const IdSet& ids, double t) const;
    /// Join Clips: takes out cuts that aren't needed, where a clip was split and both sides are still as they were.
    /// Returns the clips left.
    IdSet joinClips(const IdSet& ids, double t);
    void remove(const IdSet& ids, bool ripple);
    void rippleRemove(double a, double b, const IdSet& tracks);
    /// Ripple Delete: deletes clips and closes the gap on their tracks, and on every other track that's empty there, so
    /// later titles and sounds stay with their shots. A track with something else playing there (music) stays as it is.
    /// Taking out something over a picture that stays (a title, a sound effect) closes up its own track only.
    void rippleDelete(const IdSet& ids);
    /// Opens `gap` seconds of empty time at `t` on these tracks, the reverse of `rippleRemove`: clips crossing `t`
    /// are cut there, and everything after moves later together. Locked tracks are left alone.
    void insertGap(double t, double gap, const IdSet& tracks);
    /// Moves one end of a clip (and the clips in `ids`, linked to it) and everything after it on every unlocked
    /// track by as much. Longer: later clips make room, and ones already playing there (music) stay whole.
    /// Shorter: that time comes out of every track, as with Ripple Trim.
    void rippleTrim(const Clip& clip, const IdSet& ids, double start, double end);
    void setSpeed(const IdSet& ids, double speed, bool sticky = false);
    void setRamp(const IdSet& ids, double speed, double p1, double p2, double p3, double p4,
                 double start, double end, bool sticky = false);
    void retime(const IdSet& ids, bool sticky, const std::function<void(Clip&)>& change);
    std::map<Uuid, Clip> carried(const std::map<Uuid, Clip>& edited) const;
    bool fits(const std::map<Uuid, Clip>& changed) const;
    struct Blocker { Uuid clipID; bool isRightEdge; };
    /// Stationary clip edges that block `changed` from fitting without overlap (e.g. a detached audio tail
    /// on A1 stopping a sticky video trim on V1). `isRightEdge` marks which side of the blocking clip is hit.
    std::vector<Blocker> trimBlockers(const std::map<Uuid, Clip>& changed) const;

    // Transitions
    const Clip* previousTouching(const Clip& c) const;
    const Clip* nextTouching(const Clip& c) const;
    std::optional<TransitionSpan> transitionSpan(const Clip& a, const Clip& b) const;
    TransitionPlan transitionPlan(const Clip& c) const;
    /// O(1) variant when the caller already has clips sorted per track.
    TransitionPlan transitionPlan(const Clip& c, const Clip* prev, const Clip* next) const;
    /// Final Cut's way of making room: a dissolve into a clip that has too little unused footage on either side of
    /// the cut trims that much off the start of the clip coming in (and its sound), and everything after it on those
    /// tracks moves up to close the gap.
    void makeRoomForTransitions(const IdSet& ids);
    /// How a video transition reaches the sound attached to its clips, as in Final Cut.
    AudioCrossfade audioCrossfade(const Clip& c) const;

    // Gaps
    std::optional<Range> gap(const Uuid& track, double t) const;
    double pullLeft(const Uuid& track, double time, double amount);
    void closeAllGaps(const Uuid& track);
    void unlink(const IdSet& ids);
    void fitClips(const IdSet& toMedia);
    void sanitize();

    // Paths (Project.swift / MediaFolders.swift)
    void stampRelativePaths(const QString& projectDir);
    int resolveMovedMedia(const QString& projectDir);
    const MediaFolder* linkedFolder(const QString& path) const;
    void movePaths(const QString& from, const QString& to);
    bool isHidden(const QString& path) const;
    void pruneFolders(const std::set<Uuid>& keeping = {});

    // Captions (Captions.swift)
    std::vector<Clip> captionedClips() const;
    IdSet captionTargets(const IdSet& ids) const;
    IdSet defaultCaptionTargets() const;
    void addCaptions(const IdSet& ids);
    void removeCaptions(const IdSet& ids);
    void removeCaptionTrack();
    void setCaptionText(const CaptionBlock& block, const QString& text);

private:
    /// `a` and `b` as the one clip they were cut from, if that's all the cut between them is.
    std::optional<Clip> joined(const Clip& a, const Clip& b) const;
    struct Join { std::vector<Clip> joined; IdSet gone; };
    std::optional<Join> nextJoin(const IdSet& ids, double t) const;
    void makeRoom(double t, double gap, const IdSet& ids, bool moving);
    double headRoom(const Clip& c) const;
    double tailRoom(const Clip& c) const;
};

/// `db <= -59.5` is silence.
double dbToLinear(double db);
/// "−∞ dB", "+1.5 dB", "−3.0 dB", "0.0 dB" (with a real minus sign).
QString formatDB(double db);

} // namespace er
