#include "ZoomMove.h"
#include <algorithm>
#include <cmath>
#include <tuple>

namespace er {

ZoomMove ZoomMove::starter(Mode mode, double length) {
    const double m = std::min({std::max(length * 0.25, 0.5), 2.0, length / 2});
    ZoomMove z;
    z.mode = mode;
    switch (mode) {
    case Mode::zoomIn: z.p1 = 0; z.p2 = m; z.p3 = length; z.p4 = length; break;
    case Mode::zoomOut: z.p1 = 0; z.p2 = 0; z.p3 = length - m; z.p4 = length; break;
    case Mode::inOut: z.p1 = 0; z.p2 = m; z.p3 = length - m; z.p4 = length; break;
    }
    return z;
}

double ZoomMove::amount(double u) const {
    switch (mode) {
    case Mode::zoomIn: return ramp(u, p1, p2);
    case Mode::zoomOut: return 1 - ramp(u, p3, p4);
    case Mode::inOut: return u < p3 ? ramp(u, p1, p2) : 1 - ramp(u, p3, p4);
    }
    return 0;
}

double ZoomMove::ramp(double u, double a, double b) const {
    if (!(b - a > 1e-6)) return u >= a ? 1 : 0;
    const double k = std::min(std::max((u - a) / (b - a), 0.0), 1.0);
    return smooth ? k * k * (3 - 2 * k) : k;
}

double ZoomMove::zoomedTime(double length) const {
    switch (mode) {
    case Mode::zoomIn: return std::min(std::max(p2, 0.0), std::max(0.0, length - 1e-3));
    case Mode::zoomOut: return std::min(std::max(0.0, p3 - 1e-3), std::max(0.0, length - 1e-3));
    case Mode::inOut: return std::min(std::max(p2, 0.0), std::max(0.0, length - 1e-3));
    }
    return 0;
}

void ZoomMove::fit(double length) {
    auto c = [&](double v) { return std::min(std::max(v, 0.0), length); };
    p1 = c(p1); p2 = std::max(p1, c(p2)); p3 = std::max(p2, c(p3)); p4 = std::max(p3, c(p4));
}

void ZoomMove::shift(double d, double length) {
    p1 -= d; p2 -= d; p3 -= d; p4 -= d;
    fit(length);
}

ZoomMove ZoomMove::scaled(double length, double other) const {
    if (!(length > 0) || !(std::abs(length - other) > 1e-9)) return *this;
    const double k = other / length;
    ZoomMove m = *this;
    m.p1 *= k; m.p2 *= k; m.p3 *= k; m.p4 *= k;
    m.fit(other);
    return m;
}

AxisMove AxisMove::starter(ZoomMove::Mode mode, double from, double length) {
    const ZoomMove z = ZoomMove::starter(mode, length);
    AxisMove a;
    a.mode = mode; a.from = from; a.p1 = z.p1; a.p2 = z.p2; a.p3 = z.p3; a.p4 = z.p4; a.smooth = z.smooth;
    return a;
}

ZoomMove AxisMove::asZoom() const {
    ZoomMove z;
    z.mode = mode; z.p1 = p1; z.p2 = p2; z.p3 = p3; z.p4 = p4; z.smooth = smooth;
    return z;
}

double AxisMove::startTime(double length) const {
    switch (mode) {
    case ZoomMove::Mode::zoomIn:
    case ZoomMove::Mode::inOut: return std::min(std::max(p1, 0.0), std::max(0.0, length - 1e-3));
    case ZoomMove::Mode::zoomOut: return std::min(std::max(p4, 0.0), std::max(0.0, length - 1e-3));
    }
    return 0;
}

void AxisMove::fit(double length) {
    auto c = [&](double v) { return std::min(std::max(v, 0.0), length); };
    p1 = c(p1); p2 = std::max(p1, c(p2)); p3 = std::max(p2, c(p3)); p4 = std::max(p3, c(p4));
}

void AxisMove::shift(double d, double length) {
    p1 -= d; p2 -= d; p3 -= d; p4 -= d;
    fit(length);
}

AxisMove AxisMove::scaled(double length, double other) const {
    if (!(length > 0) || !(std::abs(length - other) > 1e-9)) return *this;
    const double k = other / length;
    AxisMove m = *this;
    m.p1 *= k; m.p2 *= k; m.p3 *= k; m.p4 *= k;
    m.fit(other);
    return m;
}

std::optional<ClipTransform> ClipTransform::at(double u) const {
    if (!zoom && !xMove && !yMove) {
        ClipTransform t = *this;
        std::tie(t.x, t.y) = zoomedOffset();
        if (t.isIdentity()) return std::nullopt;
        return t;
    }
    ClipTransform t;
    const double kz = zoom ? zoom->amount(u) : 1;
    const double startScale = zoom ? zoom->startScale() : 1.0;
    t.scale = zoom ? startScale + (scale - startScale) * kz : scale;
    const auto o = zoomedOffset();
    // When zooming from > 100% without an explicit X/Y move, scale offset proportionally with (t.scale - 1)
    // so the subject stays smoothly framed (reduces to exact `o * kz` when starting from 100%).
    const double offsetFactor = [&] {
        if (!zoom) return 1.0;
        if (!(startScale > 1.001) || !(scale > 1.001)) return kz;
        return (t.scale - 1) / (scale - 1);
    }();
    t.x = xMove ? xMove->from + (o.first - xMove->from) * xMove->amount(u) : o.first * offsetFactor;
    t.y = yMove ? yMove->from + (o.second - yMove->from) * yMove->amount(u) : o.second * offsetFactor;
    if (t.fills()) {
        const double m = (t.scale - 1) / 2;
        t.x = std::min(std::max(t.x, -m), m);
        t.y = std::min(std::max(t.y, -m), m);
    }
    if (t.isIdentity()) return std::nullopt;
    return t;
}

double ClipTransform::clampedAxis(double v) const {
    if (!fills()) return v;
    const double m = (scale - 1) / 2;
    return std::min(std::max(v, -m), m);
}

void ClipTransform::clampOffsets() {
    if (!fills()) return;
    std::tie(x, y) = zoomedOffset();
    if (xMove) xMove->from = clampedAxis(xMove->from);
    if (yMove) yMove->from = clampedAxis(yMove->from);
}

void ClipTransform::shiftMoves(double d, double length) {
    if (zoom) zoom->shift(d, length);
    if (xMove) xMove->shift(d, length);
    if (yMove) yMove->shift(d, length);
}

void ClipTransform::fitMoves(double length) {
    if (zoom) zoom->fit(length);
    if (xMove) xMove->fit(length);
    if (yMove) yMove->fit(length);
}

std::pair<double, double> ClipTransform::zoomedOffset() const {
    if (!fills()) return {x, y};
    const double m = (scale - 1) / 2;
    return {std::min(std::max(x, -m), m), std::min(std::max(y, -m), m)};
}

} // namespace er
