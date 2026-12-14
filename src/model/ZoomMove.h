// ZoomMove.swift and ClipTransform (Project.swift), ported literally.
#pragma once
#include "Types.h"
#include <algorithm>

namespace er {

/// A zoom over a clip, set on its Scale: the picture moves between the full frame and the clip's Scale and
/// position (the zoomed-in framing), in, out, or in and back out.
struct ZoomMove {
    enum class Mode { zoomIn /* "in" */, inOut, zoomOut /* "out" */ };
    Mode mode = Mode::zoomIn;
    /// Optional starting scale (nil = 1.0, the full frame; keeps older .room projects identical).
    std::optional<double> from;
    /// Seconds from the clip's start: the move in runs `p1...p2`, the move out `p3...p4`.
    double p1 = 0, p2 = 0, p3 = 0, p4 = 0;
    /// Eased at both ends of each move; otherwise at an even pace.
    bool smooth = true;
    Extra extra;

    /// Starting scale of the zoom (1.0 when `from` is nil).
    double startScale() const { return from.value_or(1.0); }
    /// New zooms always start as In; the graph switches them to In/Out or Out (1.2: no remembered mode).
    static constexpr Mode newMode = Mode::zoomIn;

    static ZoomMove starter(Mode mode, double length);
    /// How far in at `u` seconds into the clip: 0 is the full frame, 1 the clip's Scale.
    double amount(double u) const;
    /// Where it's all the way in, for showing the zoomed framing.
    double zoomedTime(double length) const;
    /// Kept within a clip `length` long and in order.
    void fit(double length);
    /// After the clip's start moves later by `d` seconds (its head trimmed), so the zoom stays on its picture.
    void shift(double d, double length);
    /// The same move on a clip of another length: its points at the same fractions of the clip.
    ZoomMove scaled(double length, double other) const;

    bool operator==(const ZoomMove&) const = default;

private:
    double ramp(double u, double a, double b) const;
};

/// An animated move on X or Y over a clip, sharing the same curve shape as `ZoomMove`:
/// moves between `from` (starting offset) and the clip's `x`/`y` (target offset), in, in/out, or out.
struct AxisMove {
    ZoomMove::Mode mode = ZoomMove::Mode::zoomIn;
    /// Starting offset in normalized frame coordinates (same units as `ClipTransform.x` / `y`).
    double from = 0;
    /// Seconds from the clip's start: `from -> target` runs `p1...p2`, return `target -> from` runs `p3...p4`.
    double p1 = 0, p2 = 0, p3 = 0, p4 = 0;
    /// Eased at both ends of each move; otherwise constant speed (linear).
    bool smooth = true;
    Extra extra;

    static AxisMove starter(ZoomMove::Mode mode, double from, double length);
    ZoomMove asZoom() const;
    /// Progress 0...1 at `u` seconds into the clip: 0 is `from`, 1 is the clip's `x` or `y`.
    double amount(double u) const { return asZoom().amount(u); }
    /// Where the move is all the way at its target (`x` / `y`).
    double targetTime(double length) const { return asZoom().zoomedTime(length); }
    /// Where the move is at its starting offset (`from`).
    double startTime(double length) const;
    void fit(double length);
    void shift(double d, double length);
    AxisMove scaled(double length, double other) const;
    bool operator==(const AxisMove&) const = default;
};

/// Scale and position of a clip within the frame.
struct ClipTransform {
    /// 1 is fitted to the frame.
    double scale = 1.0;
    /// Offset of the clip's centre from the frame's centre, as a fraction of the frame's width and
    /// height. Positive y is down.
    double x = 0.0, y = 0.0;
    /// Moving between the full frame and this framing over the clip (the zoom button on Scale).
    std::optional<ZoomMove> zoom;
    /// Moving across X over the clip (the keyframe button on X).
    std::optional<AxisMove> xMove;
    /// Moving down Y over the clip (the keyframe button on Y).
    std::optional<AxisMove> yMove;
    Extra extra;

    static constexpr double scaleMin = 0.05, scaleMax = 10.0;
    /// Note: compares the model fields only, like Swift's `self == ClipTransform()`.
    bool isIdentity() const { return scale == 1.0 && x == 0.0 && y == 0.0 && !zoom && !xMove && !yMove; }
    /// The framing at `u` seconds into the clip, with any zoom or X/Y move applied; nil when that's the plain full frame.
    std::optional<ClipTransform> at(double u) const;
    /// Bigger than the frame: placed by where it frames, never past its edges.
    bool fills() const { return scale > 1.001; }
    /// The offset when all the way in, kept so a picture bigger than the frame still covers it.
    std::pair<double, double> zoomedOffset() const;
    /// Maximum allowed offset on X/Y for the current scale when zoomed in, or full-frame reach when <= 100%.
    double axisReach() const { return fills() ? std::max(0.0, (scale - 1) / 2) : (1 + scale) / 2; }
    /// Clamps a normalized X or Y offset to the clip's allowed framing range when zoomed in.
    double clampedAxis(double v) const;
    /// Clamps stored target and starting X/Y offsets after a scale change when zoomed in.
    void clampOffsets();
    /// Shifts / fits every move after a head trim or a length change (Clip.trimHead/trimTail).
    void shiftMoves(double d, double length);
    void fitMoves(double length);

    bool operator==(const ClipTransform&) const = default;
};

} // namespace er
