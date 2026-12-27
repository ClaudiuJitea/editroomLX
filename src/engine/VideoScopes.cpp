#include "VideoScopes.h"
#include "rendering/ColorMath.h"
#include <algorithm>
#include <cstring>

namespace er {

namespace {
/// Red's and blue's share of brightness, out of 256 (green has the rest): Rec.2020 in HDR, else Rec.709.
struct Weights { int r, b; };
constexpr Weights weights(bool hdr) { return hdr ? Weights{67, 15} : Weights{54, 19}; }

/// Where a colour (0 to 255 a channel) falls: its brightness, and its column and row in the vectorscope.
struct Place { int y, column, row; };
inline Place place(int r, int g, int b, Weights w) {
    const int y = (w.r * r + (256 - w.r - w.b) * g + w.b * b) >> 8;
    return {y, std::min(255, 128 + (b - y) * 128 / (256 - w.b)), std::max(0, 127 - (r - y) * 128 / (256 - w.r))};
}
} // namespace

void VideoScopes::setOn(bool on) {
    if (on == on_) return;
    on_ = on;
    if (!on_ && traces_) { traces_.reset(); emit changed(); }
}

void VideoScopes::update(std::shared_ptr<const Traces> t) {
    if (!on_ || (!t && !traces_)) return;
    traces_ = std::move(t);
    emit changed();
}

QPointF VideoScopes::target(int r, int g, int b, bool hdr) {
    const Place p = place(r, g, b, weights(hdr));
    return QPointF(p.column / 255.0, p.row / 255.0);
}

std::shared_ptr<const VideoScopes::Traces> VideoScopes::read(const std::vector<uint8_t>& points, bool hdr) {
    if (points.size() < size_t(ER_SCOPE_W) * ER_SCOPE_H * 4) return nullptr;
    const Weights w = weights(hdr);
    // The three traces, one above the other.
    constexpr int side = 256, size = side * side;
    std::vector<uint8_t> out(size_t(size) * 3, 0);
    // A single hit shows; more brighten it.
    auto hit = [&out](int i, int more = 20) { uint8_t& v = out[size_t(i)]; v = v == 0 ? 80 : uint8_t(std::min(255, int(v) + more)); };
    const uint8_t* p = points.data();
    for (int sy = 0; sy < ER_SCOPE_H; ++sy) {
        for (int x = 0; x < side; ++x, p += 4) {
            const int r = p[0], g = p[1], b = p[2];
            const Place at = place(r, g, b, w);
            hit((255 - at.y) * side + x);
            const int third = size + x / 3;
            hit(third + (255 - r) * side);
            hit(third + (255 - g) * side + 85);
            hit(third + (255 - b) * side + 170);
            hit(size * 2 + at.row * side + at.column, 3);
        }
    }
    auto part = [&out](int i) {
        QImage img(side, side, QImage::Format_Grayscale8);
        for (int y = 0; y < side; ++y) std::memcpy(img.scanLine(y), &out[size_t(i * size + y * side)], side);
        return img;
    };
    return std::make_shared<const Traces>(Traces{part(0), part(1), part(2)});
}

} // namespace er
