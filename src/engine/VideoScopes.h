// VideoScopes.swift: the video scopes' traces, the timeline's finished picture, after every effect, as a waveform, RGB
// parade and vectorscope. Nothing runs or is kept while they're hidden. The player takes the picture's points (256 × 144
// spread over the frame) as it composes it, on the GPU where there is one, so nothing is read back but those.
#pragma once
#include <QImage>
#include <QObject>
#include <QPointF>
#include <memory>
#include <optional>
#include <vector>

namespace er {

class VideoScopes : public QObject {
    Q_OBJECT
public:
    /// One 8-bit image each, white on black.
    struct Traces { QImage waveform, parade, vectorscope; };
    using QObject::QObject;

    /// Shown or not. Hidden, the traces are let go.
    void setOn(bool on);
    bool on() const { return on_; }
    /// The player read a frame, or has nothing to show (none). One that comes once they're hidden isn't shown.
    void update(std::shared_ptr<const Traces> t);
    const Traces* traces() const { return traces_.get(); }

    /// The least time between two frames read: at most 15 a second.
    static constexpr double interval = 1.0 / 15;
    /// The traces of a frame's points (CpuRenderer::scopePoints: red, green, blue and a spare byte each, 0 to 255).
    static std::shared_ptr<const Traces> read(const std::vector<uint8_t>& points, bool hdr);
    /// A colour's place in the vectorscope, 0 to 1 from the top left.
    static QPointF target(int r, int g, int b, bool hdr);

signals:
    void changed();

private:
    bool on_ = false;
    std::shared_ptr<const Traces> traces_;
};

} // namespace er
