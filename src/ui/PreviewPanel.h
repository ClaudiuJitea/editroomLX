// PreviewView.swift: the viewer and the transport under it.
//   The viewer: the composed frame at the sequence's shape (rounded 3, a faint rim), fitted, or at 25–200% with
//   scrolling when it's bigger than the space. Dragging in it moves the one picked picture (a title, or a clip's
//   framing, snapping back to centre). On an empty timeline it says how to start, and a click imports. A library
//   item being hover-scrubbed, or a trimmed edge's frame, shows over it, labelled.
//   Beside it, when shown, the video scopes.
//   The transport: the time (click to type one), the length; previous edit, back a frame, play, forward a frame,
//   next edit; the playback speed (when it isn't normal), loop, the scopes, the output meters, the viewer zoom, the
//   full-screen viewer. In a narrow window some are left out (TransportFit).
#pragma once
#include <QVulkanInstance>
#include <QTimer>
#include <QWindow>
#include <memory>
#include "Controller.h"
#include <QWidget>

class QScrollArea;

namespace er {

class Viewer : public QWidget {
    Q_OBJECT
public:
    explicit Viewer(Controller& c, QWidget* parent = nullptr);
    /// The Vulkan window (and its surface) goes before the instance it was made on (a tab's views going).
    ~Viewer() override;
    void setFrame(const QImage& img) { frame_ = img; update(); }
    /// The picture's place in the widget.
    QRectF picture() const;
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override { promptHover_ = false; update(); }
    void resizeEvent(QResizeEvent*) override { updatePresenting(); }
    /// Scrolled (zoomed in): what's in view moved.
    void moveEvent(QMoveEvent*) override { updatePresenting(); }
    void showEvent(QShowEvent*) override { updatePresenting(); }
    void hideEvent(QHideEvent*) override { updatePresenting(); }
public:
    /// The picture straight from the GPU (a Vulkan window over it) when nothing has to be painted on top: else the
    /// read-back frame is painted. EDITROOM_PRESENT=0 always paints.
    void updatePresenting();
    bool presenting() const;
    /// Whether this viewer's screen is in HDR mode (HdrScreens), as last told to the player.
    bool hdrScreen() const { return hdrScreen_; }
private:
    std::unique_ptr<QVulkanInstance> vulkan_;
    QWindow* present_ = nullptr;
    QWidget* presentBox_ = nullptr;
    bool hdrScreen_ = false;
    /// Tells the player whether the screen the viewer is on is in HDR mode.
    void updateHdrScreen();
    /// The one visual clip in the selection, which dragging in the viewer moves.
    std::optional<Clip> target() const;
    void drawEmptyPrompt(QPainter& p, const QRectF& r);
    QRectF promptRect() const;
    Controller& c_;
    QImage frame_;
    std::optional<std::pair<double, double>> moveStart_;
    /// Parked on the start of an X/Y move when the drag began: the drag sets where that move starts.
    std::pair<bool, bool> moveEditStart_{false, false};
    /// The picked clip's mask, to size, move and turn in the viewer while it's stopped.
    enum class MaskPart { right, left, bottom, top, centre };
    std::optional<Clip> maskClip() const;
    /// Where the clip's picture is placed now (scale, and offset in widget pixels), and points on it in the widget.
    std::tuple<double, double, double> placed(const Clip& c) const;
    QPointF maskPoint(const Clip& c, double lx, double ly) const;
    std::vector<std::pair<MaskPart, QPointF>> maskDots(const Clip& c) const;
    void drawMask(QPainter& p, const Clip& c) const;
    void dragMask(const Clip& c, QPointF translation);
    std::optional<MaskPart> maskDrag_;
    std::optional<ClipMask> maskStart_;
    QPointF press_;
    bool dragging_ = false;
    bool promptHover_ = false;
};

class TransportBar;
class VideoScopesPanel;

class PreviewPanel : public QWidget {
    Q_OBJECT
public:
    explicit PreviewPanel(Controller& c, QWidget* parent = nullptr);
    ~PreviewPanel() override;
    Viewer* viewer() const { return viewer_; }
    /// The viewer's zoom: none fits the frame to the space.
    void setZoom(std::optional<double> z);
    std::optional<double> zoom() const { return zoom_; }
protected:
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
private:
    void place();
    void updateScopes();
    Controller& c_;
    QScrollArea* area_;
    Viewer* viewer_;
    VideoScopesPanel* scopes_;
    TransportBar* bar_;
    std::optional<double> zoom_;
};

} // namespace er
