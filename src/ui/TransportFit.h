// PreviewView.swift (TransportFit): what the playback bar leaves out when it's narrow, so nothing runs into anything
// else. The time, Play and Full Screen always stay; everything that goes is on a key or in the View menu too, apart from
// the meters, the total and the zoom.
#pragma once
#include <array>
#include <set>

namespace er::TransportFit {

enum class Part { total, scopes, meters, edits, loop, zoom, frames, speed };
inline constexpr std::array<Part, 8> parts = {Part::total, Part::scopes, Part::meters, Part::edits, Part::loop, Part::zoom, Part::frames, Part::speed};
/// The least space between the three groups.
inline constexpr double gap = 12;
inline constexpr double speedWidth = 44;

inline double needed(const std::set<Part>& out, double time, double total, double zoom) {
    auto gone = [&out](Part p) { return out.count(p) > 0; };
    const double left = time + (gone(Part::total) ? 0 : 10 + total);
    const double middle = 66 + (gone(Part::frames) ? 0 : 72) + (gone(Part::edits) ? 0 : 72);
    const double right = 28 + (gone(Part::loop) ? 0 : 38) + (gone(Part::scopes) ? 0 : 38)
        + (gone(Part::meters) ? 0 : 28) + (gone(Part::zoom) ? 0 : 10 + zoom)
        + (gone(Part::speed) ? 0 : 10 + speedWidth);
    return left + middle + right + gap * 2;
}

/// The first to go is the first in `Part`, and each only when what's left still doesn't fit.
inline std::set<Part> hidden(double width, double time, double total, double zoom, bool scopes, bool speed = false) {
    std::set<Part> out;
    if (!scopes) out.insert(Part::scopes);
    if (!speed) out.insert(Part::speed);
    for (const Part part : parts) {
        if (needed(out, time, total, zoom) <= width) break;
        out.insert(part);
    }
    return out;
}

} // namespace er::TransportFit
