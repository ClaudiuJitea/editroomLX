// The effects a clip can have added (Mac 1.1.4–1.3.7): Project.swift's ClipMask, HueSaturation, LevelsAdjust,
// VoiceIsolation, ClipBlend/BlendMode, FilmGrain and ChromaKey; Equalizer.swift; and the colour-table maths of
// ClipEffects.swift (Hue/Saturation, Levels, green screen), ported literally. Pure data and maths: no GUI, no engine.
#pragma once
#include "Types.h"
#include <array>
#include <map>
#include <vector>

namespace er {

/// A clip's mask: a rectangle on its picture (before Transform moves and scales it, so it goes along), with rounded
/// corners and a soft edge, keeping what's inside it or what's outside. Position and size are fractions of the
/// frame (centre x and y from the top left); `feather` is in points of a 1080-pixel-tall frame; `corners` is 0-100,
/// 100 fully round (a circle when square).
struct ClipMask {
    bool on = true;
    double x = 0.5, y = 0.5;
    double width = 0.6, height = 0.6;
    /// Degrees, clockwise.
    double rotation = 0.0;
    double feather = 0.0;
    double corners = 0.0;
    bool keepOutside = false;
    /// A soft shadow under the masked picture, 0-100 (darker and softer together); nil or 0 for none.
    std::optional<double> shadow;
    Extra extra;
    /// The shadow it casts, if any, in the drop shadow's own terms.
    std::optional<TextShadow> dropShadow() const;
    bool operator==(const ClipMask&) const = default;
};

/// Hue/Saturation, as in Photoshop: a shift for all colours (Master) and for each range of them, kept apart.
struct HueSaturation {
    enum class Range { master, reds, yellows, greens, cyans, blues, magentas };
    static constexpr std::array<Range, 7> allRanges{Range::master, Range::reds, Range::yellows, Range::greens,
                                                    Range::cyans, Range::blues, Range::magentas};
    static QString key(Range r);   // "master", "reds"…
    static QString label(Range r); // "Master", "Reds"…
    static std::optional<Range> range(const QString& key);
    /// The middle of the range on the colour wheel, in degrees (nil for Master: every colour).
    static std::optional<double> hue(Range r);
    struct Shift {
        /// Degrees, -180...180.
        double hue = 0.0;
        /// -100...100.
        double saturation = 0.0;
        /// -100...100.
        double lightness = 0.0;
        Extra extra;
        bool isZero() const { return hue == 0 && saturation == 0 && lightness == 0; }
        bool operator==(const Shift&) const = default;
    };
    bool on = true;
    std::map<Range, Shift> shifts;
    Extra extra;
    Shift shift(Range r) const { auto it = shifts.find(r); return it == shifts.end() ? Shift() : it->second; }
    bool isNeutral() const;
    bool operator==(const HueSaturation&) const = default;
};

/// Levels, as in Photoshop's input sliders: what's at `black` (0-255) or darker becomes black, at `white` or
/// brighter becomes white, and what's between is spread out over the whole range.
struct LevelsAdjust {
    bool on = true;
    double black = 0.0;
    double white = 255.0;
    /// Photoshop's middle (gamma) point: above 1 lifts the midtones, below darkens them; black and white stay put.
    /// Optional so projects from before it read as 1.
    std::optional<double> midtones;
    Extra extra;
    static constexpr double midtoneMin = 0.01, midtoneMax = 9.99;
    double gamma() const;
    bool isNeutral() const;
    /// Where the middle line sits on the 0...255 scale, the Midtones value shown.
    double midPoint() const;
    /// How near black or white the middle line may go.
    std::pair<double, double> midRange() const;
    /// The midtones (gamma) that put the middle line at `x` (0...255); nil when that's the middle.
    std::optional<double> midtonesAt(double x) const;
    bool operator==(const LevelsAdjust&) const = default;
};

/// Voice Isolation, as Final Cut's: the voice kept (with a fixed, gentle polish) and everything else turned down by
/// `amount` (0-100): 0 leaves all of it, 100 takes it all out.
struct VoiceIsolation {
    bool on = true;
    double amount = 100.0;
    Extra extra;
    /// What a file's two made-ahead sounds play at: the voice, and everything else.
    std::pair<double, double> mix() const { return {1, 1 - std::min(std::max(amount, 0.0), 100.0) / 100}; }
    bool operator==(const VoiceIsolation&) const = default;
};

/// Photoshop's (and Premiere's) blend modes, worked out on the picture's gamma-encoded values as theirs are.
enum class BlendMode {
    normal, darken, multiply, colorBurn, linearBurn, lighten, screen, colorDodge, add,
    overlay, softLight, hardLight, difference, exclusion, hue, saturation, color, luminosity
};
namespace Blend {
QString raw(BlendMode m);     // "colorBurn"
std::optional<BlendMode> fromRaw(const QString& s);
QString label(BlendMode m);   // "Color Burn"
/// For agents: color_burn, soft_light…
QString key(BlendMode m);
std::optional<BlendMode> fromKey(const QString& key);
/// The menu's groups, as Photoshop's: darkening, lightening, contrast, comparing, colour.
const std::vector<std::vector<BlendMode>>& groups();
const std::vector<BlendMode>& all();
} // namespace Blend

/// How a clip's picture combines with the tracks under it, as a layer's blend mode and opacity in Photoshop.
struct ClipBlend {
    bool on = true;
    /// Screen to start with: the usual one for light leaks, flares and dust shot on black.
    BlendMode mode = BlendMode::screen;
    /// 0...100.
    double opacity = 100.0;
    Extra extra;
    /// Changes nothing: Normal at full opacity.
    bool isNeutral() const { return mode == BlendMode::normal && opacity >= 100; }
    bool operator==(const ClipBlend&) const = default;
};

/// Film grain: soft clumps of mixed sizes, with a little colour (as colour film's dye clouds), strongest in the
/// midtones but never gone from the shadows or highlights, a new pattern every frame.
struct FilmGrain {
    bool on = true;
    /// How strong, 0...100: 45 is fine cinematic grain.
    double amount = 45.0;
    /// How big the grains are, 0...100.
    double size = 30.0;
    /// How uneven: 0 is even, as fine film grain is; up mixes in bigger clumps.
    double roughness = 10.0;
    /// How much colour is in it, 0...100: 0 is black-and-white film's grain. Optional so earlier saves read as 10.
    std::optional<double> chroma;
    Extra extra;
    double colour() const { return chroma.value_or(10); }
    bool operator==(const FilmGrain&) const = default;
};

/// Green screen (or blue): that colour taken out of the picture. `threshold` (0-100) is how much of it goes,
/// `feather` (0-100) how softly the edge goes from kept to taken out.
struct ChromaKey {
    bool on = true;
    bool blue = false;
    double threshold = 40.0;
    double feather = 10.0;
    Extra extra;
    bool operator==(const ChromaKey&) const = default;
};

/// A clip's equalizer: Bass, Mid and Treble, each boosted or cut, and a low cut under the rumble.
struct Equalizer {
    /// One band as the filter plays it.
    struct Band { double hz, db, q; };
    enum class Preset { clearerVoice, backgroundMusic, fuller, crisper, phoneCall };
    static constexpr std::array<Preset, 5> allPresets{Preset::clearerVoice, Preset::backgroundMusic, Preset::fuller,
                                                      Preset::crisper, Preset::phoneCall};
    static QString title(Preset p);
    /// The name agents use: clearer_voice.
    static QString key(Preset p);
    static Equalizer equalizer(Preset p);

    static constexpr double dbMin = -12.0, dbMax = 12.0;
    /// The low cut: a high-pass at this frequency.
    static constexpr double rumbleHz = 80.0, rumbleQ = 0.71;
    static constexpr int bandCount = 3;

    /// Off keeps the settings and leaves the sound alone.
    bool on = true;
    bool cutRumble = false;
    /// Below about 150 Hz, around 1 kHz, and above about 5 kHz, in dB.
    double bass = 0.0, mid = 0.0, treble = 0.0;
    Extra extra;

    Equalizer() = default;
    Equalizer(double b, double m, double t, bool rumble = false) : cutRumble(rumble), bass(b), mid(m), treble(t) {}

    /// The bands the filter plays: a low shelf, a broad bell and a high shelf.
    std::array<Band, 3> bands() const { return {{{150, bass, 0.7}, {1000, mid, 0.7}, {5000, treble, 0.7}}}; }
    /// It changes the sound: on, with the low cut or a slider off zero.
    bool active() const;
    /// The preset these settings are, if they're one.
    std::optional<Preset> preset() const;
    /// Model fields only (not `extra`), as Swift's synthesized ==.
    bool same(const Equalizer& o) const { return on == o.on && cutRumble == o.cutRumble && bass == o.bass && mid == o.mid && treble == o.treble; }
    bool operator==(const Equalizer&) const = default;
};

/// A clip's equalizer over its stretch of the timeline.
struct EqualizerSpan { double start, end; Equalizer eq; };

namespace ClipEffectsMath {
constexpr int adjustDimension = 32;
constexpr int keyDimension = 48;
/// A colour through Hue/Saturation (ClipEffects.adjust).
void adjust(double& r, double& g, double& b, const HueSaturation& hs);
/// One colour table (RGBA float, red fastest) for a clip's Hue/Saturation then Levels; empty when neither changes
/// anything. Cached (33 entries, as the Mac).
std::vector<float> adjustTable(const std::optional<HueSaturation>& hs, const std::optional<LevelsAdjust>& levels);
/// The green-screen table: premultiplied RGBA, 48³ (ClipEffects.table(for:)). Cached (17 entries).
std::vector<float> keyTable(const ChromaKey& key);
/// SplitMix64's finisher (ClipEffects.scramble).
quint64 scramble(quint64 x);
} // namespace ClipEffectsMath

} // namespace er
