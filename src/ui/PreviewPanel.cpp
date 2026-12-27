#include "PreviewPanel.h"
#include "HdrScreens.h"
#include <QGuiApplication>
#include <QPlatformSurfaceEvent>
#include "LevelMeter.h"
#include "Symbols.h"
#include "Theme.h"
#include "TransportFit.h"
#include "VideoScopesPanel.h"
#include "Widgets.h"
#include "model/Timecode.h"
#include <QAbstractButton>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace er {

namespace {

QColor alpha(QColor c, double a) { c.setAlphaF(float(c.alphaF() * a)); return c; }

/// A button drawn by a function.
class Painted : public QAbstractButton {
public:
    using Paint = std::function<void(QPainter&, const QRectF&, bool hovering)>;
    Painted(QSize size, Paint paint, QWidget* parent = nullptr) : QAbstractButton(parent), paint_(std::move(paint)) { setFixedSize(size); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        paint_(p, QRectF(rect()), underMouse());
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
    Paint paint_;
};

/// IconButton (Theme.swift): a symbol at 0.46 of the button's size; lit when active or hovered.
Painted* iconButton(std::function<QString()> symbol, int size, std::function<bool()> active, std::function<QString()> help, std::function<void()> action) {
    auto* b = new Painted(QSize(size, size), [symbol, size, active](QPainter& p, const QRectF& r, bool hovering) {
        const bool on = active && active();
        p.setPen(Qt::NoPen);
        if (on) { p.setBrush(Theme::ink(0.1)); p.drawRoundedRect(r, 7, 7); }
        else if (hovering) { p.setBrush(Theme::hover()); p.drawRoundedRect(r, 7, 7); }
        Symbols::draw(p, symbol(), r.center(), size * 0.46, on || hovering ? Theme::text() : Theme::textDim(), 500);
    });
    b->setToolTip(help());
    QObject::connect(b, &QAbstractButton::clicked, b, [b, action, help] { action(); b->setToolTip(help()); b->update(); });
    return b;
}

} // namespace

// MARK: Viewer

namespace {
/// The window frames are presented in: input passes through to the viewer under it (dragging the picture).
class PresentWindow : public QWindow {
public:
    PresentWindow(PlaybackEngine& engine, QVulkanInstance* vk, std::function<void()> ready) : engine_(engine), ready_(std::move(ready)) {
        setSurfaceType(QSurface::VulkanSurface);
        setVulkanInstance(vk);
        setFlag(Qt::WindowTransparentForInput);
    }
    ~PresentWindow() override { release(); }
    bool ready() const { return surface_ != nullptr; }
protected:
    /// The swapchain goes before the surface does (the window container destroys the platform window, surface and
    /// all, before this window's destructor runs).
    bool event(QEvent* e) override {
        if (e->type() == QEvent::PlatformSurface
            && static_cast<QPlatformSurfaceEvent*>(e)->surfaceEventType() == QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
            release();
        return QWindow::event(e);
    }
    void release() {
        if (surface_) engine_.setPresentSurface(nullptr, 0, 0);
        surface_ = nullptr;
    }
    void exposeEvent(QExposeEvent*) override {
        if (!isExposed() || surface_) return;
        surface_ = reinterpret_cast<void*>(QVulkanInstance::surfaceForWindow(this));
        if (surface_ && !engine_.setPresentSurface(surface_, pixels().width(), pixels().height())) surface_ = nullptr;
        if (ready_) ready_();
    }
    void resizeEvent(QResizeEvent*) override {
        if (!surface_) return;
        engine_.setPresentSurface(surface_, pixels().width(), pixels().height());
        engine_.redraw();
    }
private:
    QSize pixels() const { return (QSizeF(size()) * devicePixelRatio()).toSize(); }
    PlaybackEngine& engine_;
    std::function<void()> ready_;
    void* surface_ = nullptr;
};
} // namespace

Viewer::~Viewer() {
    delete presentBox_;
    presentBox_ = nullptr;
    present_ = nullptr;
    vulkan_.reset();
}

bool Viewer::presenting() const { return present_ && presentBox_ && presentBox_->isVisible() && c_.engine().presenting(); }

void Viewer::updatePresenting() {
    // On X11 and Wayland, whenever there's a window system to present to (EDITROOM_PRESENT=0 always paints).
    static const bool allowed = qEnvironmentVariable("EDITROOM_PRESENT") != QLatin1String("0")
        && (QGuiApplication::platformName() == QLatin1String("xcb") || QGuiApplication::platformName() == QLatin1String("wayland"));
    auto* panel = qobject_cast<PreviewPanel*>(parentWidget() ? parentWidget()->parentWidget() ? parentWidget()->parentWidget()->parentWidget() : nullptr : nullptr);
    // (Not while Magic's thinking scene is over the window: it dims and draws on the picture.)
    const bool overlay = window() && window()->property("magicOverlay").toBool();
    // Zoomed in, only the part of the picture in view is presented, in a window over just that part (a native window
    // isn't clipped by the scroll area around it).
    const QRectF pic = picture();
    QRectF shown = pic;
    if (panel && panel->zoom()) shown = pic.intersected(QRectF(visibleRegion().boundingRect()));
    const bool wanted = allowed && isVisible() && !overlay && !shown.isEmpty() && shown.width() >= 8 && shown.height() >= 8
                     && !c_.model().project().clips.empty() && !c_.sourcePreview().current() && !maskClip();
    if (wanted && !present_ && c_.engine().presentInstance()) {
        vulkan_ = std::make_unique<QVulkanInstance>();
        vulkan_->setVkInstance(reinterpret_cast<VkInstance>(c_.engine().presentInstance()));
        if (vulkan_->create()) {
            auto* w = new PresentWindow(c_.engine(), vulkan_.get(), [this] { updatePresenting(); });
            present_ = w;
            presentBox_ = QWidget::createWindowContainer(w, this);
            // Only this window is native: not the viewer, the panels and the window around it.
            presentBox_->setAttribute(Qt::WA_DontCreateNativeAncestors);
            presentBox_->setAttribute(Qt::WA_TransparentForMouseEvents);
            presentBox_->setFocusPolicy(Qt::NoFocus);
            presentBox_->setGeometry(shown.toAlignedRect());
        } else {
            vulkan_.reset();
        }
    }
    if (!present_) return;
    const QRect place = shown.toAlignedRect();
    const bool ready = static_cast<PresentWindow*>(present_)->ready();
    presentBox_->setGeometry(place);
    if (pic.width() > 0 && pic.height() > 0)
        c_.engine().setPresentRegion((place.left() - pic.left()) / pic.width(), (place.top() - pic.top()) / pic.height(),
                                     (place.right() + 1 - pic.left()) / pic.width(), (place.bottom() + 1 - pic.top()) / pic.height());
    presentBox_->setVisible(wanted);
    // The screen may have changed too (the window moved to another one).
    if (window() && window()->windowHandle() && !property("hdrWatch").toBool()) {
        setProperty("hdrWatch", true);
        connect(window()->windowHandle(), &QWindow::screenChanged, this, [this] { updateHdrScreen(); });
    }
    updateHdrScreen();
    c_.engine().setPresenting(wanted && ready);
}

Viewer::Viewer(Controller& c, QWidget* parent) : QWidget(parent), c_(c) {
    setMouseTracking(true);
    connect(&c_, &Controller::frame, this, [this](const QImage& img, double) {
        setFrame(img);
        // A trim's picture gives way to the edit's own.
        if (c_.sourcePreview().waitingForTimelineFrame()) c_.sourcePreview().clear();
    });
    connect(&c_.model(), &EditorModel::playingChanged, this, [this] { if (c_.sourcePreview().waitingForTimelineFrame() && !c_.model().isPlaying()) c_.sourcePreview().clear(); });
    connect(&c_.sourcePreview(), &SourcePreview::changed, this, [this] { updatePresenting(); update(); });
    connect(&c_.model(), &EditorModel::changed, this, [this] { updatePresenting(); update(); });
    connect(&c_.model(), &EditorModel::viewerOnlyChanged, this, [this] { updatePresenting(); update(); });
    // The mask's handles follow the selection, the playhead (a moving clip) and playback (hidden while playing).
    connect(&c_.model(), &EditorModel::selectionChanged, this, [this] { updatePresenting(); update(); });
    connect(&c_.model(), &EditorModel::playingChanged, this, [this] { updatePresenting(); update(); });
    connect(&c_.model(), &EditorModel::playheadChanged, this, [this] { if (maskClip()) update(); });
    // An HDR project is shown with the screen's headroom while the screen is in HDR mode (the Mac's EDR viewer).
    connect(&HdrScreens::instance(), &HdrScreens::changed, this, [this] { updateHdrScreen(); });
}

void Viewer::updateHdrScreen() {
    const bool on = HdrScreens::instance().on(screen());
    if (on == hdrScreen_) return;
    hdrScreen_ = on;
    c_.engine().setHdrScreen(on);
}

QRectF Viewer::picture() const {
    const Project& proj = c_.model().project();
    const double aspect = double(proj.width) / std::max(1, proj.height);
    auto* panel = qobject_cast<PreviewPanel*>(parentWidget() ? parentWidget()->parentWidget() ? parentWidget()->parentWidget()->parentWidget() : nullptr : nullptr);
    double w, h;
    if (panel && panel->zoom()) {
        // 100% is one frame pixel per screen pixel.
        w = proj.width * *panel->zoom() / devicePixelRatioF();
        h = w / aspect;
    } else {
        w = std::min(double(width()), height() * aspect);
        h = w / aspect;
    }
    return QRectF((width() - w) / 2, (height() - h) / 2, w, h);
}

std::optional<Clip> Viewer::target() const {
    const EditorModel& m = c_.model();
    std::vector<Clip> visual;
    for (const auto& id : m.selection()) if (const Clip* cl = m.project().clip(id); cl && cl->kind != ClipKind::audio) visual.push_back(*cl);
    return visual.size() == 1 ? std::optional<Clip>(visual.front()) : std::nullopt;
}

std::optional<Clip> Viewer::maskClip() const {
    const auto c = target();
    if (!c || !c->isTransformable() || !c->mask || !c->mask->on) return std::nullopt;
    if (c_.model().isPlaying() || c_.sourcePreview().current()) return std::nullopt;
    return c;
}

std::tuple<double, double, double> Viewer::placed(const Clip& c) const {
    const QRectF r = picture();
    if (!c.transform) return {1, 0, 0};
    const auto t = c.transform->at(c_.model().playhead() - c.start);
    if (!t) return {1, 0, 0};
    return {t->scale, t->x * r.width(), t->y * r.height()};
}

/// A point in the mask's own frame (unturned, from its centre, at the picture's size) where it shows in the viewer.
QPointF Viewer::maskPoint(const Clip& c, double lx, double ly) const {
    const QRectF r = picture();
    const ClipMask& m = *c.mask;
    const auto [k, dx, dy] = placed(c);
    const double a = m.rotation * M_PI / 180;
    const double rx = lx * std::cos(a) - ly * std::sin(a), ry = lx * std::sin(a) + ly * std::cos(a);
    const QPointF centre(r.left() + r.width() / 2 + (m.x * r.width() - r.width() / 2) * k + dx,
                         r.top() + r.height() / 2 + (m.y * r.height() - r.height() / 2) * k + dy);
    return centre + QPointF(rx * k, ry * k);
}

std::vector<std::pair<Viewer::MaskPart, QPointF>> Viewer::maskDots(const Clip& c) const {
    const QRectF r = picture();
    const double hw = c.mask->width * r.width() / 2, hh = c.mask->height * r.height() / 2;
    return {{MaskPart::right, maskPoint(c, hw, 0)}, {MaskPart::left, maskPoint(c, -hw, 0)},
            {MaskPart::bottom, maskPoint(c, 0, hh)}, {MaskPart::top, maskPoint(c, 0, -hh)},
            {MaskPart::centre, maskPoint(c, 0, 0)}};
}

/// Its outline (solid snapping yellow when a perfect square), a dot on each edge to size it, a ring to move it.
void Viewer::drawMask(QPainter& p, const Clip& c) const {
    const QRectF r = picture();
    const double hw = c.mask->width * r.width() / 2, hh = c.mask->height * r.height() / 2;
    const bool square = std::abs(hw - hh) < 0.25;
    QPolygonF corners({maskPoint(c, -hw, -hh), maskPoint(c, hw, -hh), maskPoint(c, hw, hh), maskPoint(c, -hw, hh)});
    QPen pen(square ? Theme::snap() : QColor(255, 255, 255, 230), square ? 1.5 : 1);
    if (!square) pen.setDashPattern({4, 3});
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawPolygon(corners);
    for (const auto& [part, at] : maskDots(c)) {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 90));
        if (part == MaskPart::centre) {
            p.drawEllipse(at, 7.5, 7.5);
            p.setPen(QPen(Qt::white, 2));
            p.setBrush(Qt::NoBrush);
            p.drawEllipse(at, 5.5, 5.5);
        } else {
            p.drawRoundedRect(QRectF(at.x() - 5.5, at.y() - 5.5, 11, 11), 3, 3);
            p.setBrush(square ? Theme::snap() : QColor(Qt::white));
            p.drawRoundedRect(QRectF(at.x() - 4.5, at.y() - 4.5, 9, 9), 2, 2);
        }
    }
}

void Viewer::dragMask(const Clip& c, QPointF d) {
    if (!maskStart_ || !maskDrag_) return;
    const QRectF r = picture();
    const double w = r.width(), h = r.height();
    const ClipMask s = *maskStart_;
    const double k = std::get<0>(placed(c));
    const MaskPart part = *maskDrag_;
    ClipMask n = s;
    if (part == MaskPart::centre) {
        n.x = s.x + d.x() / k / w;
        n.y = s.y + d.y() / k / h;
    } else {
        // The drag in the mask's own (unturned) frame; both edges move, from its middle.
        const double a = s.rotation * M_PI / 180;
        const double lx = (d.x() * std::cos(a) + d.y() * std::sin(a)) / k;
        const double ly = (-d.x() * std::sin(a) + d.y() * std::cos(a)) / k;
        const double dx = part == MaskPart::right ? 1 : part == MaskPart::left ? -1 : 0;
        const double dy = part == MaskPart::bottom ? 1 : part == MaskPart::top ? -1 : 0;
        // Within 6 points on screen of a square, it's a square (so 100% corners makes a circle).
        if (dx != 0) {
            double nw = std::clamp(s.width + 2 * lx * dx / w, 0.02, 2.0);
            const double sq = s.height * h / w;
            if (std::abs(nw - sq) * w * k < 6) nw = sq;
            n.width = nw;
        }
        if (dy != 0) {
            double nh = std::clamp(s.height + 2 * ly * dy / h, 0.02, 2.0);
            const double sq = s.width * w / h;
            if (std::abs(nh - sq) * h * k < 6) nh = sq;
            n.height = nh;
        }
    }
    const Uuid id = c.id;
    c_.model().live([&](Project& p) { if (auto i = p.index(id); i && p.clips[*i].mask) p.clips[*i].mask = n; }, false);
}

QRectF Viewer::promptRect() const {
    const QRectF r = picture();
    return QRectF(r.center().x() - r.width() * 0.31, r.center().y() - r.height() * 0.29, r.width() * 0.62, r.height() * 0.58);
}

/// What the viewer shows on an empty timeline: a dashed drop area with a film frame and an arrow. The viewer is
/// black in every theme, so on Light this uses Dark's colours.
void Viewer::drawEmptyPrompt(QPainter& p, const QRectF& area) {
    const Palette& pal = Theme::isLight() ? Palette::dark : Theme::p();
    const bool hasMedia = !c_.model().project().assets.empty();
    const QColor text = Theme::hex(pal.text), faint = Theme::hex(pal.textFaint);
    const QRectF box = promptRect();
    QPen dash(promptHover_ ? Theme::hex(pal.ink, 0.3) : Theme::hex(pal.outline), 1.5);
    dash.setDashPattern({5 / 1.5, 4 / 1.5});
    p.setPen(dash);
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(box.adjusted(0.75, 0.75, -0.75, -0.75), 16, 16);
    // The film frame and the arrow, on a 74-wide grid, 96 × 70.
    const QFont title = Theme::font(13, 600), sub = Theme::font(11.5);
    const QString titleText = hasMedia ? QStringLiteral("Drag media from the library to the timeline") : QStringLiteral("Drop video, audio or images anywhere");
    const QString subText = hasMedia ? QStringLiteral("or double-click it to add it at the playhead")
                                     : QStringLiteral("or press Ctrl+I to import  ·  MP4, MOV, MKV, WebM, WAV, MP3, JPG, PNG");
    // Centred when they wrap (a vertical frame is narrow), and kept off the dashed edge.
    const QRectF textArea = box.adjusted(22, 0, -22, 0);
    const int wrap = Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap;
    const double titleH = QFontMetricsF(title).boundingRect(QRectF(0, 0, textArea.width(), 1e4), wrap, titleText).height();
    const double subH = QFontMetricsF(sub).boundingRect(QRectF(0, 0, textArea.width(), 1e4), wrap, subText).height();
    const double total = 70 + 16 + titleH + 16 + subH;
    const QRectF art(box.center().x() - 48, box.center().y() - total / 2, 96, 70);
    const double s = art.width() / 74;
    auto pt = [&](double x, double y) { return QPointF(art.left() + x * s, art.top() + y * s); };
    QPainterPath frame;
    frame.addRoundedRect(QRectF(pt(1, 9), pt(59, 49)), 5 * s, 5 * s);
    for (double y : {17.0, 41.0}) { frame.moveTo(pt(1, y)); frame.lineTo(pt(59, y)); }
    for (double x : {9.0, 19.0, 29.0, 39.0, 49.0}) {
        frame.moveTo(pt(x, 9)); frame.lineTo(pt(x, 17));
        frame.moveTo(pt(x, 41)); frame.lineTo(pt(x, 49));
    }
    p.setPen(QPen(faint, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(frame);
    QPainterPath arrow;
    arrow.moveTo(pt(66, 4)); arrow.lineTo(pt(66, 24));
    arrow.moveTo(pt(59, 17)); arrow.lineTo(pt(66, 24)); arrow.lineTo(pt(73, 17));
    p.setPen(QPen(text, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(arrow);
    double y = art.bottom() + 16;
    p.setFont(title);
    p.setPen(text);
    p.drawText(QRectF(textArea.left(), y, textArea.width(), titleH), wrap, titleText);
    y += titleH + 16;
    p.setFont(sub);
    p.setPen(faint);
    p.drawText(QRectF(textArea.left(), y, textArea.width(), subH), wrap, subText);
    (void)area;
}

void Viewer::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setRenderHint(QPainter::Antialiasing);
    const EditorModel& m = c_.model();
    const Project& proj = m.project();
    p.fillRect(rect(), m.viewerOnly() ? QColor(Qt::black) : Theme::bg());
    const QRectF r = picture();
    // Square, as the export is.
    p.save();
    p.setClipRect(r);
    p.fillRect(r, Qt::black);
    // Only a frame of the viewer's own shape: one made for the sequence's old shape (it went from vertical to wide,
    // say) would be stretched to fill, so the viewer is black for that moment instead.
    const bool fits = !frame_.isNull() && r.height() > 0 && frame_.height() > 0
        && std::abs((double(frame_.width()) / frame_.height()) / (r.width() / r.height()) - 1) < 0.02;
    if (fits && !proj.clips.empty()) p.drawImage(r, frame_);
    // A library item being hover-scrubbed, or a trimmed edge's frame, shows here, labelled so it isn't mistaken
    // for the edit. Until its first frame is decoded, the viewer's own picture stays showing underneath.
    const auto& s = c_.sourcePreview().current();
    if (s) {
        if (!s->image.isNull()) {
            p.fillRect(r, Qt::black);
            const QSizeF fit = QSizeF(s->image.size()).scaled(r.size(), Qt::KeepAspectRatio);
            p.drawImage(QRectF(r.center().x() - fit.width() / 2, r.center().y() - fit.height() / 2, fit.width(), fit.height()), s->image);
        }
        const double fps = s->asset.fps > 1 ? s->asset.fps : 30;
        const QString time = Timecode::string(s->time, fps);
        const QFont name = Theme::font(11.5, 600), mono = Theme::mono(11.5, 400);
        const double nw = s->note.isEmpty() ? QFontMetricsF(name).horizontalAdvance(s->asset.name) + 6 : 0;
        const double tw = QFontMetricsF(mono).horizontalAdvance(time);
        const QRectF label(r.left() + 10, r.top() + 10, nw + tw + 16, 24);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 166));
        p.drawRoundedRect(label, 6, 6);
        // On the picture, so light type in every theme. Trimming a clip's edge: just the time.
        if (s->note.isEmpty()) {
            p.setFont(name);
            p.setPen(QColor(0xF2, 0xF2, 0xF0));
            p.drawText(QRectF(label.left() + 8, label.top(), nw, label.height()), Qt::AlignVCenter | Qt::AlignLeft, s->asset.name);
        }
        p.setFont(mono);
        p.setPen(s->note.isEmpty() ? QColor(0x9A, 0x9A, 0x96) : QColor(0xF2, 0xF2, 0xF0));
        p.drawText(QRectF(label.left() + 8 + nw, label.top(), tw, label.height()), Qt::AlignVCenter | Qt::AlignLeft, time);
    }
    p.restore();
    // Its faint edge just outside the picture, not over it.
    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(Theme::ink(0.05), 1));
    p.setBrush(Qt::NoBrush);
    p.drawRect(r.adjusted(-1, -1, 0, 0));
    p.setRenderHint(QPainter::Antialiasing);
    // Nothing on the timeline yet: say how to start, and take a click as "import".
    if (proj.clips.empty() && !s) drawEmptyPrompt(p, r);
    if (const auto mc = maskClip()) {
        p.save();
        p.setClipRect(r.adjusted(-12, -12, 12, 12));
        drawMask(p, *mc);
        p.restore();
    }
}

void Viewer::mousePressEvent(QMouseEvent* e) {
    press_ = e->position();
    dragging_ = false;
    maskDrag_.reset();
    maskStart_.reset();
    // A mask's handle, before the picture under it.
    if (const auto mc = maskClip(); mc && e->button() == Qt::LeftButton) {
        for (const auto& [part, at] : maskDots(*mc))
            if (std::abs(e->position().x() - at.x()) <= 11 && std::abs(e->position().y() - at.y()) <= 11) {
                maskDrag_ = part;
                maskStart_ = *mc->mask;
                break;
            }
    }
}

void Viewer::mouseMoveEvent(QMouseEvent* e) {
    EditorModel& m = c_.model();
    if (!(e->buttons() & Qt::LeftButton)) {
        const bool h = m.project().clips.empty() && promptRect().contains(e->position());
        if (h != promptHover_) { promptHover_ = h; update(); }
        return;
    }
    if (!dragging_ && (e->position() - press_).manhattanLength() < 2) return;
    dragging_ = true;
    if (maskDrag_) {
        if (auto mc = target()) dragMask(*mc, e->position() - press_);
        return;
    }
    auto c = target();
    const QRectF pic = picture();
    const double w = pic.width(), h = pic.height();
    const QPointF tr = e->position() - press_;
    // Picked captions: all of them move together, as they share one place.
    if (!c && (m.captionsFocused() || !m.captionSelection().empty()) && m.project().captions) {
        const CaptionStyle& style = m.project().captions->style;
        if (!moveStart_) moveStart_ = std::make_pair(style.across(), style.y);
        const double width = m.project().width, height = m.project().height;
        const double nx = std::round(std::clamp(moveStart_->first + tr.x() / w, 0.0, 1.0) * width) / width;
        const double ny = std::round(std::clamp(moveStart_->second + tr.y() / h, 0.1, 0.95) * height) / height;
        m.setCaptionStyle([&](CaptionStyle& cs) {
            cs.x = std::abs(nx - CaptionStyle::restingAcross(cs.alignment())) * width < 0.5 ? std::nullopt : std::optional<double>(nx);
            cs.y = ny;
        }, true);
        return;
    }
    if (!c) return;
    if (c->kind == ClipKind::text) {
        if (!moveStart_) moveStart_ = std::make_pair(c->text.x, c->text.y);
        const double nx = std::clamp(moveStart_->first + tr.x() / w, 0.0, 1.0);
        const double ny = std::clamp(moveStart_->second + tr.y() / h, 0.0, 1.0);
        const Uuid id = c->id;
        m.live([&](Project& p) { if (auto i = p.index(id)) { p.clips[*i].text.x = nx; p.clips[*i].text.y = ny; } }, false);
    } else if (c->isTransformable()) {
        const ClipTransform tf = c->transform.value_or(ClipTransform());
        if (!moveStart_) {
            const double u = m.playhead() - c->start;
            auto parked = [&](const std::optional<AxisMove>& mv) {
                return mv && u >= -1e-3 && u <= c->duration + 1e-3 && mv->amount(u) <= 0.001;
            };
            moveEditStart_ = {parked(tf.xMove), parked(tf.yMove)};
            // Parked on the start of an X/Y move, the drag sets where it starts; otherwise it's shown at the zoomed
            // (or target) framing and sets that.
            if (!moveEditStart_.first && !moveEditStart_.second) {
                if (tf.zoom) m.showZoomed(c->id);
                else if (tf.xMove) m.showAxisTarget(c->id, EditorModel::TransformAxis::x);
                else if (tf.yMove) m.showAxisTarget(c->id, EditorModel::TransformAxis::y);
            }
            const auto zo = tf.zoomedOffset();
            moveStart_ = std::make_pair(moveEditStart_.first ? tf.xMove->from : zo.first, moveEditStart_.second ? tf.yMove->from : zo.second);
        }
        double nx = moveStart_->first + tr.x() / w;
        double ny = moveStart_->second + tr.y() / h;
        // Snap back to centre within a few points.
        if (std::abs(nx) * w < 5) nx = 0;
        if (std::abs(ny) * h < 5) ny = 0;
        // Zoomed in, the picture can't be pulled past the frame's edge.
        if (tf.fills()) {
            const double mm = (tf.scale - 1) / 2;
            nx = std::clamp(nx, -mm, mm);
            ny = std::clamp(ny, -mm, mm);
        }
        const double width = m.project().width, height = m.project().height;
        const Uuid id = c->id;
        m.live([&](Project& p) {
            auto i = p.index(id);
            if (!i) return;
            ClipTransform t = p.clips[*i].transform.value_or(ClipTransform());
            const double rx = std::round(nx * width) / width, ry = std::round(ny * height) / height;
            if (moveEditStart_.first && t.xMove) t.xMove->from = rx; else t.x = rx;
            if (moveEditStart_.second && t.yMove) t.yMove->from = ry; else t.y = ry;
            if (t.isIdentity()) p.clips[*i].transform.reset(); else p.clips[*i].transform = t;
        }, false);
    }
}

void Viewer::mouseReleaseEvent(QMouseEvent* e) {
    EditorModel& m = c_.model();
    maskDrag_.reset();
    maskStart_.reset();
    if (dragging_) {
        moveStart_.reset();
        moveEditStart_ = {false, false};
        m.commitLive();
    } else if (m.project().clips.empty() && m.project().assets.empty() && promptRect().contains(e->position())) {
        c_.showImportPanel();
    }
    dragging_ = false;
}

// MARK: Transport

/// The current time. Click it to type a time to jump to: Return or clicking away goes there, Esc cancels.
class TimecodeField : public QWidget {
public:
    explicit TimecodeField(Controller& c, QWidget* parent) : QWidget(parent), c_(c) {
        setFixedHeight(26);
        setToolTip(QStringLiteral("Click to type a time"));
        field_ = new QLineEdit(this);
        field_->setFrame(false);
        field_->setFont(font());
        field_->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: 1px solid %3; border-radius: 6px; padding: 0 6px; }")
                                  .arg(Theme::field().name(), Theme::text().name(), alpha(Theme::text(), 0.85).name(QColor::HexArgb)));
        field_->hide();
        field_->installEventFilter(this);
        connect(field_, &QLineEdit::returnPressed, this, [this] { commit(); });
        refresh();
    }
    void refresh() {
        const EditorModel& m = c_.model();
        const double fps = m.project().fps;
        // The frame shown: the skimmer's while skimming, the playhead's otherwise.
        const double t = std::round(m.skimTime().value_or(m.playhead()) * fps) / fps;
        text_ = Timecode::string(t, fps);
        const QFont f = font();
        setFixedWidth(int(std::ceil(QFontMetricsF(f).horizontalAdvance(text_) + text_.size() * 0.4 + 14)));
        field_->setGeometry(rect());
        update();
    }
    QFont font() const {
        QFont f = Theme::mono(20, 500);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
        return f;
    }
    QString text() const { return text_; }
protected:
    void paintEvent(QPaintEvent*) override {
        if (editing_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse()) { p.setPen(Qt::NoPen); p.setBrush(Theme::field()); p.drawRoundedRect(QRectF(rect()), 6, 6); }
        p.setFont(font());
        p.setPen(Theme::text());
        p.drawText(rect().adjusted(7, 0, -7, 0), Qt::AlignVCenter | Qt::AlignLeft, text_);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
    void mousePressEvent(QMouseEvent*) override {
        if (editing_) return;
        editing_ = true;
        field_->setText(text_);
        field_->show();
        field_->setFocus();
        field_->selectAll();
        update();
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == field_ && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) { stop(); return true; }
        if (o == field_ && e->type() == QEvent::FocusOut && editing_) commit();
        return QWidget::eventFilter(o, e);
    }
private:
    void commit() {
        const auto t = Timecode::parse(field_->text(), c_.model().project().fps);
        stop();
        if (t) c_.model().seek(*t);
    }
    void stop() {
        editing_ = false;
        field_->hide();
        update();
    }
    Controller& c_;
    QLineEdit* field_;
    QString text_;
    bool editing_ = false;
};

/// The play button: a 46 px disc in the text colour, set off from the bar by a dark ring.
class PlayButton : public QAbstractButton {
public:
    PlayButton(Controller& c, QWidget* parent) : QAbstractButton(parent), c_(c) {
        setFixedSize(56, 56);
        setToolTip(QStringLiteral("Play / Pause (Space)"));
        connect(this, &QAbstractButton::clicked, this, [this] { c_.model().togglePlay(); });
        connect(&c_.model(), &EditorModel::playingChanged, this, qOverload<>(&QWidget::update));
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hovering = underMouse();
        const QPointF c(width() / 2.0, height() / 2.0);
        const double s = hovering ? 1.05 : 1;
        p.translate(c);
        p.scale(s, s);
        p.setPen(QPen(Theme::ink(0.05), 1));
        p.setBrush(Theme::transport());
        p.drawEllipse(QPointF(0, 0), 28 - 0.5, 28 - 0.5);
        p.setPen(Qt::NoPen);
        p.setBrush(hovering ? Theme::ink() : Theme::text());
        p.drawEllipse(QPointF(0, 0), 23, 23);
        const bool playing = c_.model().isPlaying();
        Symbols::draw(p, playing ? QStringLiteral("pause.fill") : QStringLiteral("play.fill"), QPointF(playing ? 0 : 1.5, 0), 17, Theme::onText(), 700);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    Controller& c_;
};

/// The viewer zoom: Fit, 25%, 50%, 100%, 200%.
class ZoomMenu : public QAbstractButton {
public:
    ZoomMenu(PreviewPanel* panel, QWidget* parent) : QAbstractButton(parent), panel_(panel) {
        setFixedHeight(24);
        setToolTip(QStringLiteral("Viewer zoom"));
        refresh();
        connect(this, &QAbstractButton::clicked, this, [this] {
            QMenu menu(this);
            for (const auto& [label, z] : zooms()) menu.addAction(label, this, [this, z] { panel_->setZoom(z); refresh(); });
            menu.exec(mapToGlobal(QPoint(0, height() + 2)));
        });
    }
    static std::vector<std::pair<QString, std::optional<double>>> zooms() {
        return {{QStringLiteral("Fit"), std::nullopt}, {QStringLiteral("25%"), 0.25}, {QStringLiteral("50%"), 0.5}, {QStringLiteral("100%"), 1.0}, {QStringLiteral("200%"), 2.0}};
    }
    QString label() const {
        for (const auto& [l, z] : zooms()) if (z == panel_->zoom()) return l;
        return QStringLiteral("Fit");
    }
    void refresh() {
        setFixedWidth(int(std::ceil(QFontMetricsF(Theme::font(11.5, 500)).horizontalAdvance(label()) + 4 + 8 + 16)));
        update();
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::field());
        p.drawRoundedRect(QRectF(rect()), 6, 6);
        p.setFont(Theme::font(11.5, 500));
        p.setPen(Theme::textDim());
        p.drawText(QRectF(8, 0, width() - 16, height()), Qt::AlignVCenter | Qt::AlignLeft, label());
        Symbols::draw(p, QStringLiteral("chevron.down"), QPointF(width() - 8 - 4, height() / 2.0), 7.5, Theme::textDim(), 700);
    }
private:
    PreviewPanel* panel_;
};

/// The speed the edit plays at, only at another than normal, so it isn't forgotten. Clicked, it's normal again.
class SpeedChip : public Painted {
public:
    SpeedChip(EditorModel& m, QWidget* parent)
        : Painted(QSize(int(TransportFit::speedWidth), 24), [&m](QPainter& p, const QRectF& r, bool) {
              p.setPen(Qt::NoPen);
              p.setBrush(Theme::field());
              p.drawRoundedRect(r, 6, 6);
              p.setFont(Theme::font(11.5, 500));
              p.setPen(Theme::text());
              p.drawText(r, Qt::AlignCenter, EditorModel::speedLabel(m.playbackSpeed()));
          }, parent) {
        setToolTip(QStringLiteral("Playback Speed: click for normal speed"));
        QObject::connect(this, &QAbstractButton::clicked, this, [&m] { m.setPlaybackSpeed(1); });
    }
};

/// The time on the left, the tools on the right, and the playback buttons in the middle of the bar, moved over only as
/// far as they must be to stay clear of the other two. What doesn't fit is left out (TransportFit).
class TransportBar : public QWidget {
public:
    TransportBar(Controller& c, PreviewPanel* panel, QWidget* parent) : QWidget(parent), c_(c) {
        setFixedHeight(76);
        EditorModel& m = c_.model();
        using P = TransportFit::Part;
        auto add = [this](QWidget* w, std::optional<P> part) { w->setParent(this); parts_.emplace_back(w, part); return w; };
        time_ = new TimecodeField(c_, this);
        // The length, on the time's baseline.
        length_ = new QLabel(this);
        length_->setFont(Theme::mono(11.5, 400));
        length_->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::textFaint().name()));
        length_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        {
            const QFontMetricsF big(time_->font()), small(length_->font());
            const double baseline = 13 + (big.ascent() - big.descent()) / 2;
            length_->setContentsMargins(0, int(std::round(baseline - small.ascent())), 0, 0);
        }
        add(length_, P::total);
        // The transport.
        middle_ = {
            add(iconButton([] { return QStringLiteral("backward.end.fill"); }, 32, {}, [] { return QStringLiteral("Previous Edit (Up or Shift+Left)"); },
                           [&m] { m.jumpToEdit(false); }), P::edits),
            add(iconButton([] { return QStringLiteral("backward.frame.fill"); }, 32, {}, [] { return QStringLiteral("Back One Frame (Left)"); },
                           [&m] { m.step(-1); }), P::frames),
            add(new PlayButton(c_, this), std::nullopt),
            add(iconButton([] { return QStringLiteral("forward.frame.fill"); }, 32, {}, [] { return QStringLiteral("Forward One Frame (Right)"); },
                           [&m] { m.step(1); }), P::frames),
            add(iconButton([] { return QStringLiteral("forward.end.fill"); }, 32, {}, [] { return QStringLiteral("Next Edit (Down or Shift+Right)"); },
                           [&m] { m.jumpToEdit(true); }), P::edits),
        };
        // The tools, from the right: the full-screen viewer, the zoom, the output level, the scopes, loop, the speed.
        auto* meters = new QWidget(this);
        meters->setToolTip(QStringLiteral("Output level, left and right"));
        meters->setFixedSize(4 + 2 + 4 + 8, 24);
        auto* mh = new QHBoxLayout(meters);
        mh->setContentsMargins(4, 0, 4, 0);
        mh->setSpacing(2);
        mh->addWidget(new LevelMeter(c_, std::nullopt, LevelMeter::Side::left, meters));
        mh->addWidget(new LevelMeter(c_, std::nullopt, LevelMeter::Side::right, meters));
        zoom_ = new ZoomMenu(panel, this);
        right_ = {
            add(iconButton([&m] { return m.viewerOnly() ? QStringLiteral("arrow.down.right.and.arrow.up.left") : QStringLiteral("arrow.up.left.and.arrow.down.right"); },
                           28, {}, [&m] { return m.viewerOnly() ? QStringLiteral("Exit Full Screen (F or Esc)") : QStringLiteral("Full Screen Viewer (F)"); },
                           [&m] { m.toggleViewerFullScreen(); }), std::nullopt),
            add(zoom_, P::zoom),
            add(meters, P::meters),
            add(iconButton([] { return QStringLiteral("scopes"); }, 28, [&m] { return m.showScopes(); }, [] { return QStringLiteral("Video Scopes"); },
                           [&m] { m.setShowScopes(!m.showScopes()); }), P::scopes),
            add(iconButton([] { return QStringLiteral("repeat"); }, 28, [&m] { return m.loop(); }, [] { return QStringLiteral("Loop Playback (L)"); },
                           [&m] { m.setLoop(!m.loop()); }), P::loop),
            add(new SpeedChip(m, this), P::speed),
        };
        auto refresh = [this] {
            time_->refresh();
            length_->setText(QStringLiteral("/ ") + Timecode::string(c_.model().project().duration(), c_.model().project().fps));
            arrange();
            update();
            for (auto* w : findChildren<QWidget*>()) w->update();
        };
        connect(&m, &EditorModel::playheadChanged, this, refresh);
        connect(&m, &EditorModel::playingChanged, this, refresh);
        connect(&m, &EditorModel::changed, this, refresh);
        connect(&m, &EditorModel::viewerOnlyChanged, this, refresh);
        refresh();
    }
    void arrange() {
        const EditorModel& m = c_.model();
        const double width = this->width() - 32;
        const double total = std::ceil(QFontMetricsF(length_->font()).horizontalAdvance(length_->text()));
        const auto out = TransportFit::hidden(width, time_->width(), total, zoom_->width(), !m.viewerOnly(), m.playbackSpeed() != 1);
        for (auto& [w, part] : parts_) w->setVisible(!part || !out.count(*part));
        const int mid = height() / 2;
        time_->move(16, mid - time_->height() / 2);
        length_->setGeometry(16 + time_->width() + 10, mid - 13, int(total) + 2, 26);
        const double left = time_->width() + (length_->isHidden() ? 0 : 10 + total);
        // From the right, 10 between.
        double x = 16 + width;
        for (QWidget* w : right_) {
            if (w->isHidden()) continue;
            if (x < 16 + width) x -= 10;
            x -= w->width();
            w->move(int(std::round(x)), mid - w->height() / 2);
        }
        const double right = 16 + width - x;
        // The playback buttons, 4 between; Play has 10 more on each side of its 46 (its ring is drawn outside that).
        double w = -4;
        for (QWidget* b : middle_) if (!b->isHidden()) w += 4 + (b->width() == 56 ? 66 : b->width());
        double at = 16 + std::max(left + TransportFit::gap, std::min(width / 2 - w / 2, width - right - TransportFit::gap - w));
        for (QWidget* b : middle_) {
            if (b->isHidden()) continue;
            const double room = b->width() == 56 ? 66 : b->width();
            b->move(int(std::round(at + (room - b->width()) / 2)), mid - b->height() / 2);
            at += room + 4;
        }
    }
protected:
    void resizeEvent(QResizeEvent*) override { arrange(); }
private:
    Controller& c_;
    TimecodeField* time_;
    QLabel* length_;
    ZoomMenu* zoom_;
    /// What can be left out, with which part of the bar it is.
    std::vector<std::pair<QWidget*, std::optional<TransportFit::Part>>> parts_;
    std::vector<QWidget*> middle_, right_;
};

// MARK: Panel

PreviewPanel::PreviewPanel(Controller& c, QWidget* parent) : QWidget(parent), c_(c) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto* pad = new QHBoxLayout;
    pad->setContentsMargins(16, 16, 16, 0);
    pad->setSpacing(16);
    area_ = new QScrollArea;
    area_->setFrameShape(QFrame::NoFrame);
    area_->setWidgetResizable(false);
    area_->setAlignment(Qt::AlignCenter);
    area_->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
    viewer_ = new Viewer(c_);
    area_->setWidget(viewer_);
    pad->addWidget(area_, 1);
    // The video scopes, in a column beside the picture.
    scopes_ = new VideoScopesPanel(c_.scopes());
    scopes_->hide();
    pad->addWidget(scopes_);
    v->addLayout(pad, 1);
    // The bar takes the whole width under the picture, so its controls sit in the middle of it.
    bar_ = new TransportBar(c_, this, this);
    v->addWidget(bar_);
    connect(&c_.model(), &EditorModel::changed, this, &PreviewPanel::place);
    connect(&c_.model(), &EditorModel::viewerOnlyChanged, this, [this] { update(); });
    connect(&c_.model(), &EditorModel::changed, this, &PreviewPanel::updateScopes);
    connect(&c_.model(), &EditorModel::viewerOnlyChanged, this, &PreviewPanel::updateScopes);
    connect(&c_.sourcePreview(), &SourcePreview::changed, this, &PreviewPanel::updateScopes);
    updateScopes();
}

PreviewPanel::~PreviewPanel() {
    c_.engine().setScopes(false);
    c_.scopes().setOn(false);
}

void PreviewPanel::updateScopes() {
    const EditorModel& m = c_.model();
    const bool on = m.showScopes() && !m.viewerOnly();
    scopes_->setHdr(m.project().isHDR());
    if (scopes_->isHidden() == on) {
        scopes_->setVisible(on);
        // The picture fits the space that's left, once the layout has given it out.
        QTimer::singleShot(0, this, &PreviewPanel::place);
    }
    // Not while a source clip covers the timeline's picture.
    const bool reads = on && !c_.sourcePreview().current();
    c_.scopes().setOn(reads);
    c_.engine().setScopes(reads);
}

void PreviewPanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), c_.model().viewerOnly() ? QColor(Qt::black) : Theme::bg());
}

void PreviewPanel::setZoom(std::optional<double> z) {
    zoom_ = z;
    place();
}

void PreviewPanel::resizeEvent(QResizeEvent*) {
    place();
    // The scroll area learns its new size after this: placed again once it has.
    QTimer::singleShot(0, this, &PreviewPanel::place);
}

/// Fitted, the viewer takes the space; zoomed bigger than the space, it scrolls.
void PreviewPanel::place() {
    const QSize space = area_->viewport()->size();
    QSize size = space;
    if (zoom_) {
        const Project& p = c_.model().project();
        const double w = p.width * *zoom_ / devicePixelRatioF(), h = w * p.height / std::max(1, p.width);
        size = QSize(std::max(space.width(), int(std::ceil(w))), std::max(space.height(), int(std::ceil(h))));
    }
    area_->setHorizontalScrollBarPolicy(size.width() > space.width() ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    area_->setVerticalScrollBarPolicy(size.height() > space.height() ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    viewer_->resize(size);
    viewer_->updatePresenting();
    viewer_->update();
}

} // namespace er
