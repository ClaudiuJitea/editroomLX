#include "InspectorGraphs.h"
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QImage>
#include "ExportDialog.h"
#include "Theme.h"
#include <QConicalGradient>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QToolTip>
#include <cmath>

namespace er {

namespace {

/// A dot on a graph: the text colour, 10 px (12 while held), with a 2.5 px ring in the field colour.
void drawDot(QPainter& p, QPointF at, bool held) {
    const double r = held ? 6 : 5;
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::field());
    p.drawEllipse(at, r + 2.5, r + 2.5);
    p.setBrush(Theme::text());
    p.drawEllipse(at, r, r);
}

/// The 100% (or full-frame) reference, the area under the line, and the line.
void drawGraph(QPainter& p, const QPainterPath& line, double baseY, double w) {
    QPen dash(Theme::ink(0.14), 1);
    dash.setDashPattern({2, 3});
    p.setPen(dash);
    p.drawLine(QPointF(0, baseY), QPointF(w, baseY));
    QPainterPath area = line;
    area.lineTo(w, baseY);
    area.lineTo(0, baseY);
    area.closeSubpath();
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::ink(0.05));
    p.drawPath(area);
    p.setPen(QPen(Theme::text(), 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawPath(line);
}

/// The readout beside a held dot (or the top line).
void drawLabel(QPainter& p, const QString& text, QPointF centre) {
    p.setFont(Theme::mono(10.5));
    p.setPen(Theme::text());
    const QFontMetricsF fm(p.font());
    const double w = fm.horizontalAdvance(text);
    p.drawText(QRectF(centre.x() - w / 2 - 2, centre.y() - fm.height() / 2, w + 4, fm.height()), Qt::AlignCenter, text);
}

} // namespace

// MARK: ColorWheel

ColorWheel::ColorWheel(const QString& title, WheelPoint point, double level, std::function<void(WheelPoint)> onChange,
                       std::function<void(double)> onLevel, std::function<void()> onEnd, QWidget* parent)
    : QWidget(parent), title_(title), point_(std::move(point)), level_(level), onLevel_(std::move(onLevel)),
      onChange_(std::move(onChange)), onEnd_(std::move(onEnd)) {
    // The wheel, 4, the hairline (3 above it, 14 tall), 4, the name.
    setFixedHeight(size + 4 + 3 + 14 + 4 + 16);
    setMinimumWidth(size);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    setToolTip(QStringLiteral("Drag to tint %1. Double-click to reset.").arg(title.toLower()));
}

QRectF ColorWheel::wheel() const { return QRectF((width() - size) / 2.0, 0, size, size); }
QRectF ColorWheel::line() const { return QRectF((width() - lineWidth) / 2.0, size + 4 + 3, lineWidth, 14); }

void ColorWheel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = wheel();
    const QPointF c = r.center();
    const double s = size;
    const bool active = point_.x != 0 || point_.y != 0;
    const bool lit = (underMouse() && !lineHover_ && !levelDragging_) || dragging_;
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::field());
    p.drawEllipse(r);
    // Hue ring: red at 0°, green at 120°, blue at 240°, going round clockwise (y down), matching the direction
    // the puck tints. Qt's conical gradient runs anticlockwise, so the stops are laid out backwards.
    QConicalGradient g(c, 0);
    const QColor hues[] = {Qt::red, Qt::yellow, Qt::green, Qt::cyan, Qt::blue, QColor(255, 0, 255), Qt::red};
    for (int i = 0; i <= 6; ++i) g.setColorAt(1.0 - i / 6.0, hues[i]);
    p.setOpacity(lit ? 0.95 : 0.6);
    QPainterPath ring;
    ring.addEllipse(r);
    ring.addEllipse(r.adjusted(3, 3, -3, -3));
    p.fillPath(ring, g);
    p.setOpacity(1);
    p.fillRect(QRectF(c.x() - 0.5, c.y() - (s - 14) / 2, 1, s - 14), Theme::ink(0.1));
    p.fillRect(QRectF(c.x() - (s - 14) / 2, c.y() - 0.5, s - 14, 1), Theme::ink(0.1));
    const double pr = dragging_ ? 6.5 : 5.5;
    const QPointF puck(c.x() + point_.x * (s / 2 - 8), c.y() + point_.y * (s / 2 - 8));
    p.setBrush(active ? Theme::accent() : QColor(Qt::white));
    p.setPen(QPen(QColor(0, 0, 0, 128), 1));
    p.drawEllipse(puck, pr - 0.5, pr - 0.5);

    // The range's brightness on a hairline, zero marked in the middle.
    const QRectF L = line();
    const double w = L.width(), mid = L.left() + w / 2, cy = L.center().y();
    const double x = mid + level_ / 100 * w / 2;
    p.setPen(Qt::NoPen);
    p.fillRect(QRectF(L.left(), cy - 0.5, w, 1), Theme::ink(0.14));
    p.fillRect(QRectF(mid - 0.5, cy - 3, 1, 6), Theme::ink(0.3));
    QColor fill = Theme::text();
    fill.setAlphaF(0.75);
    p.setBrush(fill);
    p.drawRoundedRect(QRectF(std::min(x, mid), cy - 1, std::abs(x - mid), 2), 1, 1);
    p.setBrush(Theme::text());
    const double kr = (levelDragging_ || lineHover_ ? 1.2 : 1.0) * 4;
    p.drawEllipse(QPointF(x, cy), kr, kr);

    // The name, with the level beside it once it's moved (and while it's dragged), in its own fixed width wide
    // enough for "-100": the name moves once when it appears, and stays put as the digits change.
    const QFont nameFont = Theme::font(11.5);
    const bool shows = level_ != 0 || levelDragging_;
    const double nameW = QFontMetricsF(nameFont).horizontalAdvance(title_);
    const double total = nameW + (shows ? 4 + 27 : 0);
    const double nx = (width() - total) / 2, ny = L.bottom() + 4;
    p.setFont(nameFont);
    p.setPen(active || level_ != 0 ? Theme::text() : Theme::textDim());
    p.drawText(QRectF(nx, ny, nameW + 1, 16), Qt::AlignLeft | Qt::AlignTop, title_);
    if (shows) {
        const int v = int(level_);
        const QString num = v == 0 ? QStringLiteral("0") : (v > 0 ? QStringLiteral("+") : QString()) + QString::number(v);
        p.setFont(Theme::mono(10.5));
        p.setPen(Theme::textDim());
        p.drawText(QRectF(nx + nameW + 4, ny, 27, 16), Qt::AlignLeft | Qt::AlignVCenter, num);
    }
}

void ColorWheel::dragLevel(double px) {
    const QRectF L = line();
    double value = ((px - L.left()) / L.width() * 2 - 1) * 100;
    value = std::round(std::clamp(value, -100.0, 100.0));
    // A small dead zone makes it easy to land exactly on zero.
    if (std::abs(value) < 3) value = 0;
    level_ = value;
    update();
    onLevel_(value);
}

void ColorWheel::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    // The brightness hairline: set where it's pressed, then dragged.
    if (line().adjusted(-4, 0, 4, 0).contains(e->position())) {
        levelDragging_ = true;
        dragLevel(e->position().x());
        return;
    }
    // Only on the wheel itself (its content shape is the circle).
    const QRectF r = wheel();
    if (QLineF(e->position(), r.center()).length() > size / 2.0) return;
    pressAt_ = e->position();
    moved_ = false;
}

void ColorWheel::mouseMoveEvent(QMouseEvent* e) {
    if (levelDragging_) { dragLevel(e->position().x()); return; }
    const bool overLine = line().adjusted(-4, 0, 4, 0).contains(e->position());
    if (overLine != lineHover_) {
        lineHover_ = overLine;
        setToolTip(overLine ? QStringLiteral("Drag to brighten or darken the %1. Double-click to reset.").arg(title_.toLower())
                            : QStringLiteral("Drag to tint %1. Double-click to reset.").arg(title_.toLower()));
        update();
    }
    if (!(e->buttons() & Qt::LeftButton) || pressAt_.isNull()) return;
    // A drag starts after 2 px.
    if (!moved_ && QLineF(e->position(), pressAt_).length() < 2) return;
    moved_ = true;
    dragging_ = true;
    const QPointF c = wheel().center();
    const double s = size;
    double x = (e->position().x() - c.x()) / (s / 2 - 8);
    double y = (e->position().y() - c.y()) / (s / 2 - 8);
    const double m = std::sqrt(x * x + y * y);
    if (m > 1) { x /= m; y /= m; }
    // A small dead zone makes it easy to return to exactly neutral.
    if (m < 0.06) { x = 0; y = 0; }
    point_.x = std::round(x * 100) / 100;
    point_.y = std::round(y * 100) / 100;
    update();
    onChange_(point_);
}

void ColorWheel::mouseReleaseEvent(QMouseEvent*) {
    pressAt_ = QPointF();
    if (levelDragging_) {
        levelDragging_ = false;
        update();
        onEnd_();
        return;
    }
    if (!dragging_) return;
    dragging_ = false;
    update();
    onEnd_();
}

void ColorWheel::mouseDoubleClickEvent(QMouseEvent* e) {
    if (line().adjusted(-4, 0, 4, 0).contains(e->position())) {
        levelDragging_ = false;
        level_ = 0;
        update();
        onLevel_(0);
        onEnd_();
        return;
    }
    if (QLineF(e->position(), wheel().center()).length() > size / 2.0) return;
    point_ = WheelPoint();
    update();
    onChange_(WheelPoint());
    onEnd_();
}

// MARK: RampButton

RampButton::RampButton(bool on, const QString& help, std::function<void()> action, QWidget* parent) : QAbstractButton(parent), on_(on) {
    setFixedSize(18, 18);
    setToolTip(help);
    setCursor(Qt::ArrowCursor);
    connect(this, &QAbstractButton::clicked, this, [action = std::move(action)] { action(); });
}

void RampButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    QColor bg = on_ ? Theme::accent() : Theme::ink(underMouse() ? 0.12 : 0.06);
    if (on_) bg.setAlphaF(0.16);
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(QRectF(rect()), 4, 4);
    // A keyframe: what changes over the clip (a speed ramp, a zoom, a move). Filled while on; 9 pt, as the Mac's.
    const QPointF c = QRectF(rect()).center();
    const double r = 4.2;
    QPainterPath g;
    g.moveTo(c.x(), c.y() - r);
    g.lineTo(c.x() + r, c.y());
    g.lineTo(c.x(), c.y() + r);
    g.lineTo(c.x() - r, c.y());
    g.closeSubpath();
    const QColor ink = on_ ? Theme::accent() : Theme::textDim();
    p.setPen(QPen(ink, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(on_ ? QBrush(ink) : QBrush(Qt::NoBrush));
    p.drawPath(g);
}

// MARK: GraphField

GraphField::GraphField(const QString& label, int fieldWidth, std::function<void(const QString&)> commit, QWidget* parent)
    : QWidget(parent), commit_(std::move(commit)) {
    auto* h = new QHBoxLayout(this);
    h->setContentsMargins(5, 0, 5, 0);
    h->setSpacing(3);
    label_ = new QLabel(label);
    label_->setFont(Theme::font(9.5, 500));
    label_->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::textFaint().name()));
    edit_ = new QLineEdit;
    edit_->setFrame(false);
    edit_->setFont(Theme::mono(10));
    edit_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    edit_->setFixedWidth(fieldWidth);
    edit_->setStyleSheet(QStringLiteral("QLineEdit { color: %1; background: transparent; border: none; padding: 0; }").arg(Theme::text().name()));
    edit_->installEventFilter(this);
    h->addWidget(label_);
    h->addWidget(edit_);
    setFixedHeight(18);
    connect(edit_, &QLineEdit::returnPressed, edit_, [this] { edit_->clearFocus(); });
    connect(edit_, &QLineEdit::editingFinished, this, [this] {
        if (!cancelled_ && edit_->text() != shown_ && commit_) commit_(edit_->text());
        cancelled_ = false;
        edit_->setText(shown_);
    });
    adjustSize();
}

void GraphField::setLabel(const QString& label) { label_->setText(label); adjustSize(); }

void GraphField::setValue(const QString& text) {
    shown_ = text;
    if (!edit_->hasFocus()) edit_->setText(text);
}

bool GraphField::editing() const { return edit_->hasFocus(); }

void GraphField::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::bg());
    p.drawRoundedRect(QRectF(rect()), 4, 4);
}

bool GraphField::eventFilter(QObject* o, QEvent* e) {
    if (o == edit_ && e->type() == QEvent::FocusIn) cancelled_ = false;
    if (o == edit_ && e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) {
        cancelled_ = true;
        edit_->setText(shown_);
        edit_->clearFocus();
        return true;
    }
    return QWidget::eventFilter(o, e);
}

// MARK: ShapeLabels

ShapeLabels::ShapeLabels(std::vector<Option> options, std::function<void(int)> pick, QWidget* parent)
    : QWidget(parent), options_(std::move(options)), pick_(std::move(pick)) {
    setFixedHeight(18);
    setFixedWidth(sizeHint().width());
}

std::vector<QRectF> ShapeLabels::rects() const {
    const QFontMetricsF fm(Theme::font(10, 500));
    std::vector<QRectF> out;
    double x = 1.5;
    for (const auto& o : options_) {
        const double w = fm.horizontalAdvance(o.label) + 12;
        out.emplace_back(x, 1.5, w, 15);
        x += w + 1.5;
    }
    return out;
}

QSize ShapeLabels::sizeHint() const {
    const auto r = rects();
    return {int(std::ceil(r.empty() ? 3 : r.back().right() + 1.5)), 18};
}

void ShapeLabels::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::bg());
    p.drawRoundedRect(QRectF(rect()), 4, 4);
    const auto r = rects();
    p.setFont(Theme::font(10, 500));
    for (size_t i = 0; i < options_.size(); ++i) {
        const bool on = options_[i].value == picked_;
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(Theme::ink(0.14));
            p.drawRoundedRect(r[i], 3, 3);
        }
        QColor c = Theme::text();
        c.setAlphaF(on ? 1 : 0.55);
        p.setPen(c);
        p.drawText(r[i], Qt::AlignCenter, options_[i].label);
    }
}

void ShapeLabels::mousePressEvent(QMouseEvent* e) {
    const auto r = rects();
    for (size_t i = 0; i < r.size(); ++i)
        if (r[i].contains(e->position())) { pick_(options_[i].value); return; }
}

bool ShapeLabels::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(e);
        const auto r = rects();
        for (size_t i = 0; i < r.size(); ++i)
            if (r[i].contains(he->pos())) { QToolTip::showText(he->globalPos(), options_[i].help, this); return true; }
        QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

// MARK: EaseButtons

EaseButtons::EaseButtons(bool smooth, std::function<void(bool)> pick, QWidget* parent) : QWidget(parent), smooth_(smooth), pick_(std::move(pick)) {
    setFixedSize(45, 18);
}

void EaseButtons::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::bg());
    p.drawRoundedRect(QRectF(rect()), 4, 4);
    for (int i = 0; i < 2; ++i) {
        const bool smooth = i == 0;
        const QRectF b(1.5 + i * 21.5, 1.5, 20, 15);
        const bool on = smooth_ == smooth;
        if (on) {
            p.setPen(Qt::NoPen);
            p.setBrush(Theme::ink(0.14));
            p.drawRoundedRect(b, 3, 3);
        }
        // EaseGlyph, 9 × 7: an S-curve or a straight line.
        const QRectF g(b.center().x() - 4.5, b.center().y() - 3.5, 9, 7);
        QPainterPath path;
        path.moveTo(g.left(), g.bottom());
        if (smooth) path.cubicTo(QPointF(g.center().x() + g.width() * 0.15, g.bottom()), QPointF(g.center().x() - g.width() * 0.15, g.top()), g.topRight());
        else path.lineTo(g.topRight());
        QColor c = Theme::text();
        c.setAlphaF(on ? 1 : 0.55);
        p.setPen(QPen(c, 1.3));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
    }
}

void EaseButtons::mousePressEvent(QMouseEvent* e) {
    const bool smooth = e->position().x() < width() / 2.0;
    if (smooth != smooth_) pick_(smooth);
}

bool EaseButtons::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* he = static_cast<QHelpEvent*>(e);
        QToolTip::showText(he->globalPos(), he->pos().x() < width() / 2 ? QStringLiteral("Smooth: eases into and out of each move")
                                                                         : QStringLiteral("Linear: moves at an even pace"), this);
        return true;
    }
    return QWidget::event(e);
}

// MARK: SpeedRampGraph

namespace {
constexpr double rampLo = 0.1, rampHi = 10.0;
/// 8 px padding around the graph; the bottom row (shapes and length) under it, 5 px below.
constexpr int pad = 8, rowGap = 5, rowHeight = 18;
} // namespace

double SpeedRampGraph::time(double f, const Clip& clip) {
    const double s0 = clip.sourceStart;
    return clip.start + clip.timelineSpan(s0, s0 + clip.sourceLength() * std::clamp(f, 0.0, 1.0));
}

SpeedRampGraph::SpeedRampGraph(const Clip& clip, double fps, QWidget* parent) : QWidget(parent), clip_(clip), fps_(fps) {
    setFixedHeight(pad + graphHeight + rowGap + rowHeight + pad);
    setMouseTracking(true);
    modes_ = new ShapeLabels({{int(Mode::rampIn), QStringLiteral("In"), QStringLiteral("Ease from one speed into another")},
                              {int(Mode::inOut), QStringLiteral("In/Out"), QStringLiteral("Ease into the speed and back out")}},
                             [this](int m) { pick(Mode(m), drawn_.value_or(shape())); }, this);
    modes_->move(pad, pad + graphHeight + rowGap);
    modes_->setPicked(int(mode(shape())));
    from_ = new GraphField(QStringLiteral("From"), 36, [this](const QString& t) { commitFrom(t); }, this);
    from_->setValue(QStringLiteral("%1%").arg(int(std::round(shape().start * 100))));
    setToolTip(QString());
}

void SpeedRampGraph::setClip(const Clip& c) {
    if (dragging_) return;
    clip_ = c;
    modes_->setPicked(int(mode(shape())));
    from_->setValue(QStringLiteral("%1%").arg(int(std::round(shape().start * 100))));
    update();
}

/// A typed starting speed: the ease in starts there (made if there's none); a way out that came back to the same
/// speed still does.
void SpeedRampGraph::commitFrom(const QString& text) {
    QString cleaned = text;
    cleaned.remove(u'%');
    bool ok = false;
    const double pct = cleaned.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(pct)) return;
    const double next = std::clamp(pct / 100, rampLo, rampHi);
    Shape d = shape();
    const bool mirrored = std::abs(d.end - d.start) < 1e-4;
    d.start = next;
    if (d.hasOut() && mirrored) d.end = next;
    if (!d.hasIn()) { d.p1 = 0; d.p2 = std::min(0.25, d.p3); }
    if (onSet) onSet(d);
}

/// The bottom row: the shapes, then From and the length on the right.
void SpeedRampGraph::layoutRow() {
    const QString len = ExportDialog::rangeLength(clip_.duration);
    const double lw = QFontMetricsF(Theme::mono(10)).horizontalAdvance(len);
    from_->move(int(width() - pad - lw - 4 - from_->width()), pad + graphHeight + rowGap);
}

/// The clip's ramp as the graph draws it.
SpeedRampGraph::Shape SpeedRampGraph::shape() const {
    const double s0 = clip_.sourceStart, L = std::max(1e-6, clip_.sourceLength()), s1 = s0 + L;
    auto f = [&](double s) { return std::clamp((s - s0) / L, 0.0, 1.0); };
    Shape out{clip_.speed, 0, 0, 1, 1, clip_.speed, clip_.speed};
    if (clip_.ramp && clip_.isRamped()) {
        const SpeedRamp& r = *clip_.ramp;
        if (r.inTo > r.inFrom && r.inTo > s0 + 1e-6) {
            out.p1 = f(r.inFrom);
            out.p2 = f(r.inTo);
            out.start = clip_.speedAtSource(s0 + out.p1 * L);
        }
        if (r.outTo > r.outFrom && r.outFrom < s1 - 1e-6) {
            out.p3 = std::max(out.p2, f(r.outFrom));
            out.p4 = std::max(out.p3, f(r.outTo));
            out.end = clip_.speedAtSource(s0 + out.p4 * L);
        }
    }
    return out;
}

QRectF SpeedRampGraph::graph() const { return QRectF(pad, pad, width() - pad * 2, graphHeight); }

double SpeedRampGraph::y(double v, double h) const {
    const double n = (std::log(std::clamp(v, rampLo, rampHi)) - std::log(rampLo)) / (std::log(rampHi) - std::log(rampLo));
    return 6 + (h - 12) * (1 - n);
}

double SpeedRampGraph::speed(double yy, double h) const {
    const double n = 1 - (yy - 6) / (h - 12);
    const double v = std::exp(std::log(rampLo) + std::clamp(n, 0.0, 1.0) * (std::log(rampHi) - std::log(rampLo)));
    // A little pull toward 100%.
    return std::abs(std::log(v)) < 0.06 ? 1 : v;
}

std::vector<std::pair<SpeedRampGraph::Part, QPointF>> SpeedRampGraph::points(const Shape& s, double w, double h) const {
    const double midY = y(s.mid, h);
    auto x = [w](double f) { return std::min(std::max(5.0, f * w), w - 5); };
    std::vector<std::pair<Part, QPointF>> out;
    // In has no way back out, so no dot to start one.
    out.push_back({Part::inEnd, QPointF(x(s.p2), midY)});
    if (mode(s) != Mode::rampIn) out.push_back({Part::outStart, QPointF(x(s.p3), midY)});
    if (s.hasIn()) out.push_back({Part::inStart, QPointF(x(s.p1), y(s.start, h))});
    if (s.hasOut()) out.push_back({Part::outEnd, QPointF(x(s.p4), y(s.end, h))});
    return out;
}

QPointF SpeedRampGraph::anchor(Part part, const Shape& s, double w, double h) const {
    auto x = [w](double f) { return std::min(std::max(5.0, f * w), w - 5); };
    switch (part) {
    case Part::inStart: return {x(s.p1), y(s.start, h)};
    case Part::outEnd: return {x(s.p4), y(s.end, h)};
    case Part::inEnd: return {x(s.p2), y(s.mid, h)};
    case Part::outStart: return {x(s.p3), y(s.mid, h)};
    case Part::line: return {(s.p2 + s.p3) / 2 * w, y(s.mid, h)};
    case Part::startLine: return {s.p1 / 2 * w, y(s.start, h)};
    case Part::endLine: return {(s.p4 + 1) / 2 * w, y(s.end, h)};
    }
    return {};
}

double SpeedRampGraph::fraction(Part part, const Shape& s) const {
    switch (part) {
    case Part::inStart: return s.p1;
    case Part::inEnd: return s.p2;
    case Part::outStart: return s.p3;
    case Part::outEnd: return s.p4;
    case Part::line: return (s.p2 + s.p3) / 2;
    case Part::startLine: return s.p1 / 2;
    case Part::endLine: return (s.p4 + 1) / 2;
    }
    return 0;
}

double SpeedRampGraph::speedAt(Part part, const Shape& s) const {
    switch (part) {
    case Part::inStart: case Part::startLine: return s.start;
    case Part::outEnd: case Part::endLine: return s.end;
    default: return s.mid;
    }
}

/// The speed line: flat at the start speed, eased into the middle speed, held, eased out to the end speed.
QPainterPath SpeedRampGraph::curve(const Shape& s, double w, double h) const {
    auto ease = [](double u) { return u * u * (3 - 2 * u); };
    auto blend = [&](double a, double b, double u) { return std::exp(std::log(a) + (std::log(b) - std::log(a)) * ease(std::clamp(u, 0.0, 1.0))); };
    auto at = [&](double x) {
        if (s.hasIn() && x < s.p2) return x <= s.p1 ? s.start : blend(s.start, s.mid, (x - s.p1) / (s.p2 - s.p1));
        if (s.hasOut() && x > s.p3) return x >= s.p4 ? s.end : blend(s.mid, s.end, (x - s.p3) / (s.p4 - s.p3));
        return s.mid;
    };
    QPainterPath path;
    const int n = 160;
    for (int i = 0; i <= n; ++i) {
        const double x = double(i) / n;
        const QPointF pt(x * w, y(at(x), h));
        if (i == 0) path.moveTo(pt); else path.lineTo(pt);
    }
    return path;
}

/// The nearest dot within reach (an inner dot when they sit together), else the flat middle.
std::optional<SpeedRampGraph::Part> SpeedRampGraph::hit(QPointF p, const Shape& s, double w, double h) const {
    std::optional<std::pair<Part, double>> near;
    for (const auto& [part, at] : points(s, w, h)) {
        const double d = std::hypot(p.x() - at.x(), p.y() - at.y());
        if (d >= 10) continue;
        const bool inner = part == Part::inEnd || part == Part::outStart;
        if (near) {
            // Two dots together: the inner one, which makes or shapes the ramp.
            if (std::abs(near->second - d) < 2) { if (inner) near = {part, d}; }
            else if (d < near->second) near = {part, d};
        } else {
            near = {part, d};
        }
    }
    if (near) {
        // Inner dots on top of each other: whichever side the drag is toward.
        if (mode(s) == Mode::inOut && (near->first == Part::inEnd || near->first == Part::outStart)) {
            const double x2 = s.p2 * w, x3 = s.p3 * w;
            if (std::abs(x2 - x3) < 10) return p.x() < (x2 + x3) / 2 ? Part::inEnd : Part::outStart;
        }
        return near->first;
    }
    const double midY = y(s.mid, h);
    if (p.x() > s.p2 * w && p.x() < s.p3 * w && std::abs(p.y() - midY) < 8) return Part::line;
    // The flat starting and ending speeds, either side of the ramps.
    if (s.hasIn() && p.x() < s.p1 * w && std::abs(p.y() - y(s.start, h)) < 8) return Part::startLine;
    if (s.hasOut() && p.x() > s.p4 * w && std::abs(p.y() - y(s.end, h)) < 8) return Part::endLine;
    return std::nullopt;
}

/// Switches shape, keeping as much of the ramp as fits the other one.
void SpeedRampGraph::pick(Mode m, const Shape& s) {
    if (m == (s.isTwoPoint() ? Mode::rampIn : Mode::inOut)) return;
    // Just the ease in: the one ease there is, or the way out turned round to come in.
    auto asIn = [](const Shape& s) {
        Shape d = s;
        if (d.hasIn()) { d.p3 = 1; d.p4 = 1; d.end = d.mid; return d; }
        return Shape{s.end, s.p3, s.p4, 1, 1, s.mid, s.end};
    };
    Shape d = asIn(s);
    if (m == Mode::inOut) {
        // Ease back to the starting speed, in the room after the first ease (made if there's little).
        if (d.p2 > 0.6) {
            const double k = 0.6 / d.p2;
            d.p1 *= k;
            d.p2 *= k;
        }
        const double room = 1 - d.p2;
        d.p3 = d.p2 + room * 0.4;
        d.p4 = d.p2 + room * 0.7;
        d.end = d.start;
    }
    if (onSet) onSet(d);
}

void SpeedRampGraph::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::field());
    p.drawRoundedRect(QRectF(rect()), 7, 7);
    const Shape s = drawn_.value_or(shape());
    const QRectF g = graph();
    const double w = g.width(), h = g.height();
    p.save();
    p.translate(g.topLeft());
    drawGraph(p, curve(s, w, h), y(1, h), w);
    for (const auto& [part, at] : points(s, w, h)) drawDot(p, at, dragging_ == part);
    if (dragging_ && dragAxis_ == Axis::vertical) {
        const QPointF a = anchor(*dragging_, s, w, h);
        // The speed beside the dot or line while it's locked vertically.
        const QString pct = QStringLiteral("%1%").arg(int(std::round(speedAt(*dragging_, s) * 100)));
        drawLabel(p, pct, QPointF(std::min(std::max(26.0, a.x()), w - 26), a.y() < 16 ? a.y() + 12 : a.y() - 11));
    }
    p.restore();
    // How long the clip plays with its ramp. (A held dot's time shows on the playhead, which follows it.)
    const double rowY = pad + graphHeight + rowGap;
    const QString len = ExportDialog::rangeLength(clip_.duration);
    const QFont mono = Theme::mono(10);
    const double lw = QFontMetricsF(mono).horizontalAdvance(len);
    const double right = width() - pad;
    p.setFont(mono);
    p.setPen(Theme::textDim());
    p.drawText(QRectF(right - lw, rowY, lw, rowHeight), Qt::AlignVCenter | Qt::AlignRight, len);
    layoutRow();
}

void SpeedRampGraph::mousePressEvent(QMouseEvent* e) {
    const QRectF g = graph();
    if (e->button() != Qt::LeftButton || !g.contains(e->position())) return;
    const Shape s = shape();
    const QPointF p = e->position() - g.topLeft();
    const auto part = hit(p, s, g.width(), g.height());
    if (!part) return;
    draggingMode_ = s.isTwoPoint() ? Mode::rampIn : Mode::inOut;
    dragging_ = part;
    dragAxis_ = *part == Part::line || *part == Part::startLine || *part == Part::endLine ? std::optional<Axis>(Axis::vertical) : std::nullopt;
    pressAt_ = e->position();
    drawn_ = s;
    if (onEditing) onEditing(true);
    mouseMoveEvent(e);
}

void SpeedRampGraph::mouseMoveEvent(QMouseEvent* e) {
    const QRectF g = graph();
    const double w = g.width(), h = g.height();
    const QPointF p = e->position() - g.topLeft();
    if (!dragging_) {
        // The cursor says what a drag would do.
        const Shape s = shape();
        if (!g.contains(e->position())) { unsetCursor(); return; }
        switch (hit(p, s, w, h).value_or(Part(-1))) {
        case Part::inEnd: case Part::outStart: case Part::inStart: case Part::outEnd: setCursor(Qt::SizeAllCursor); break;
        case Part::line: case Part::startLine: case Part::endLine: setCursor(Qt::SizeVerCursor); break;
        default: unsetCursor();
        }
        return;
    }
    // A dot goes across or up and down, whichever its first few pixels go; lines only up and down.
    if (!dragAxis_) {
        const double dx = std::abs(e->position().x() - pressAt_.x()), dy = std::abs(e->position().y() - pressAt_.y());
        if (dx < 4 && dy < 4) return;
        dragAxis_ = dx >= dy ? Axis::horizontal : Axis::vertical;
        setCursor(*dragAxis_ == Axis::horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor);
    }
    const bool across = *dragAxis_ == Axis::horizontal;
    Shape d = *drawn_;
    double f = std::clamp(p.x(), 0.0, w) / w;
    if (p.x() < 6) f = 0;
    if (p.x() > w - 6) f = 1;
    const Part part = *dragging_;
    if (across && part == Part::inEnd) {
        const bool had = d.hasIn();
        d.p2 = std::min(std::max(f, d.p1), d.p3);
        if (!d.hasIn()) { d.p1 = d.p2; d.start = d.mid; } else if (!had) { d.p1 = 0; d.start = 1; }
    } else if (across && part == Part::outStart) {
        const bool had = d.hasOut();
        d.p3 = std::max(std::min(f, d.p4), d.p2);
        if (!d.hasOut()) { d.p4 = d.p3; d.end = d.mid; } else if (!had) { d.p4 = 1; d.end = 1; }
    } else if (across && part == Part::inStart) {
        // Up to its inner dot, never onto it (pulling the inner dot back out removes a ramp).
        d.p1 = std::min(f, d.p2 - 0.01);
    } else if (across && part == Part::outEnd) {
        d.p4 = std::max(f, d.p3 + 0.01);
    } else if (part == Part::inEnd || part == Part::outStart || part == Part::line) {
        d.mid = speed(p.y(), h);
    } else if (part == Part::inStart || part == Part::startLine) {
        d.start = speed(p.y(), h);
    } else {
        d.end = speed(p.y(), h);
    }
    // A ramp squeezed to nothing is gone.
    if (!d.hasIn()) { d.p1 = 0; d.p2 = 0; d.start = d.mid; }
    if (!d.hasOut()) { d.p3 = 1; d.p4 = 1; d.end = d.mid; }
    drawn_ = d;
    update();
    if (onChange) onChange(d, across ? std::optional<double>(fraction(part, d)) : std::nullopt);
}

void SpeedRampGraph::mouseReleaseEvent(QMouseEvent*) {
    if (!dragging_) return;
    dragging_.reset();
    dragAxis_.reset();
    unsetCursor();
    drawn_.reset();
    update();
    if (onEditing) onEditing(false);
}

// MARK: ZoomGraph

ZoomGraph::ZoomGraph(const Clip& clip, const ZoomMove& zoom, double scale, double fps, QWidget* parent)
    : QWidget(parent), clip_(clip), zoom_(zoom), scale_(scale), fps_(fps) {
    setFixedHeight(pad + graphHeight + rowGap + rowHeight + pad);
    setMouseTracking(true);
    modes_ = new ShapeLabels({{int(ZoomMove::Mode::zoomIn), QStringLiteral("In"), QStringLiteral("Zoom in")},
                              {int(ZoomMove::Mode::inOut), QStringLiteral("In/Out"), QStringLiteral("Zoom in, hold, and back out")},
                              {int(ZoomMove::Mode::zoomOut), QStringLiteral("Out"), QStringLiteral("Zoom out")}},
                             [this](int m) { pick(ZoomMove::Mode(m)); }, this);
    modes_->move(pad, pad + graphHeight + rowGap);
    modes_->setPicked(int(zoom.mode));
    ease_ = new EaseButtons(zoom.smooth, [this](bool smooth) {
        ZoomMove d = zoom_;
        d.smooth = smooth;
        if (!(d == zoom_) && onSet) onSet(d);
    }, this);
    from_ = new GraphField(zoom.mode == ZoomMove::Mode::zoomOut ? QStringLiteral("To") : QStringLiteral("From"), 36,
                           [this](const QString& t) { commitFrom(t); }, this);
    from_->setValue(QStringLiteral("%1%").arg(int(std::round(zoom.startScale() * 100))));
}

void ZoomGraph::set(const Clip& clip, const ZoomMove& zoom, double scale) {
    if (dragging_) return;
    // Each clip starts its graph at its own height.
    if (clip.id != clip_.id) keptTop_ = 0;
    clip_ = clip;
    zoom_ = zoom;
    scale_ = scale;
    modes_->setPicked(int(zoom.mode));
    ease_->setSmooth(zoom.smooth);
    from_->setLabel(zoom.mode == ZoomMove::Mode::zoomOut ? QStringLiteral("To") : QStringLiteral("From"));
    from_->setValue(QStringLiteral("%1%").arg(int(std::round(zoom.startScale() * 100))));
    update();
}

/// A typed starting (or, zooming out, ending) scale.
void ZoomGraph::commitFrom(const QString& text) {
    QString cleaned = text;
    cleaned.remove(u'%');
    bool ok = false;
    const double pct = cleaned.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(pct)) return;
    const double next = std::clamp(pct / 100, ClipTransform::scaleMin, ClipTransform::scaleMax);
    ZoomMove d = zoom_;
    d.from = std::abs(next - 1) < 1e-4 ? std::nullopt : std::optional<double>(next);
    if (!(d == zoom_) && onSet) onSet(d);
}

void ZoomGraph::layoutRow() {
    const int rowY = pad + graphHeight + rowGap;
    ease_->move(width() - pad - ease_->width(), rowY);
    from_->move(ease_->x() - 4 - from_->width(), rowY);
}

double ZoomGraph::step(double scale) {
    for (double s : {3.0, 5.0}) if (scale < s * 0.97) return s;
    return ClipTransform::scaleMax;
}

std::pair<double, double> ZoomGraph::bounds() const {
    if (dragBounds_) return *dragBounds_;
    const double hi = std::max(scale_, zoom_.startScale());
    const double lo = std::min(1.0, std::min(scale_, zoom_.startScale()));
    return {std::max(ClipTransform::scaleMin, lo < 0.99 ? lo * 0.85 : 1.0), std::max(step(hi), keptTop_)};
}

QRectF ZoomGraph::graph() const { return QRectF(pad, pad, width() - pad * 2, graphHeight); }

double ZoomGraph::y(double v, double h) const {
    const auto [lo, top] = bounds();
    const double n = (std::log(std::clamp(v, lo, top)) - std::log(lo)) / std::max(1e-6, std::log(top) - std::log(lo));
    return 6 + (h - 12) * (1 - n);
}

double ZoomGraph::scaleFromY(double yy, double h) const {
    const auto [lo, top] = bounds();
    const double n = 1 - (yy - 6) / (h - 12);
    const double v = std::exp(std::log(lo) + std::clamp(n, 0.0, 1.0) * (std::log(top) - std::log(lo)));
    // Gentle snap toward 100%.
    if (std::abs(v - 1.0) < 0.04) return 1.0;
    return std::max(ClipTransform::scaleMin, std::round(v * 100) / 100);
}

double ZoomGraph::x(double t, double w) const { return std::min(std::max(5.0, t / length() * w), w - 5); }

double ZoomGraph::time(Part part, const ZoomMove& z) const {
    switch (part) {
    case Part::p1: return z.p1;
    case Part::p2: return z.p2;
    case Part::p3: return z.p3;
    case Part::p4: return z.p4;
    case Part::startLine:
        return z.mode == ZoomMove::Mode::zoomOut ? std::min(std::max(z.p4, 0.0), std::max(0.0, length() - 1e-3))
                                                 : std::min(std::max(z.p1, 0.0), std::max(0.0, length() - 1e-3));
    case Part::line: return z.mode == ZoomMove::Mode::zoomOut ? z.p3 : z.p2;
    }
    return 0;
}

std::vector<std::pair<ZoomGraph::Part, QPointF>> ZoomGraph::dots(const ZoomMove& z, double s, double w, double h) const {
    const double yEnd = y(s, h), yStart = y(z.startScale(), h);
    std::vector<std::pair<Part, QPointF>> out;
    if (z.mode != ZoomMove::Mode::zoomOut) {
        out.push_back({Part::p1, QPointF(x(z.p1, w), yStart)});
        out.push_back({Part::p2, QPointF(x(z.p2, w), yEnd)});
    }
    if (z.mode != ZoomMove::Mode::zoomIn) {
        out.push_back({Part::p3, QPointF(x(z.p3, w), yEnd)});
        out.push_back({Part::p4, QPointF(x(z.p4, w), yStart)});
    }
    return out;
}

/// Where the starting-scale line runs, before (and after) the moves.
std::vector<std::pair<double, double>> ZoomGraph::startSpans(const ZoomMove& z) const {
    switch (z.mode) {
    case ZoomMove::Mode::zoomIn: return {{0, z.p1}};
    case ZoomMove::Mode::zoomOut: return {{z.p4, length()}};
    case ZoomMove::Mode::inOut: return {{0, z.p1}, {z.p4, length()}};
    }
    return {};
}

/// Where the top line runs, between the dots at the zoomed-in scale.
std::pair<double, double> ZoomGraph::lineSpan(const ZoomMove& z) const {
    switch (z.mode) {
    case ZoomMove::Mode::zoomIn: return {z.p2, length()};
    case ZoomMove::Mode::zoomOut: return {0, z.p3};
    case ZoomMove::Mode::inOut: return {z.p2, z.p3};
    }
    return {0, 0};
}

QPainterPath ZoomGraph::curve(const ZoomMove& z, double s, double w, double h) const {
    QPainterPath path;
    const int n = 160;
    const double s0 = std::max(z.startScale(), 1e-3), s1 = std::max(s, 1e-3);
    for (int i = 0; i <= n; ++i) {
        const double u = double(i) / n * length();
        const double v = std::exp(std::log(s0) + (std::log(s1) - std::log(s0)) * z.amount(u));
        const QPointF pt(u / length() * w, y(v, h));
        if (i == 0) path.moveTo(pt); else path.lineTo(pt);
    }
    return path;
}

std::optional<ZoomGraph::Part> ZoomGraph::hit(QPointF p, const ZoomMove& z, double s, double w, double h) const {
    std::optional<std::pair<Part, double>> near;
    for (const auto& [part, at] : dots(z, s, w, h)) {
        const double d = std::hypot(p.x() - at.x(), p.y() - at.y());
        if (d < 10 && d < (near ? near->second : INFINITY)) near = {part, d};
    }
    if (near) return near->first;
    const auto span = lineSpan(z);
    if (p.x() > x(span.first, w) && p.x() < x(span.second, w) && std::abs(p.y() - y(s, h)) < 8) return Part::line;
    for (const auto& [a, b] : startSpans(z))
        if (p.x() > x(a, w) && p.x() < x(b, w) && std::abs(p.y() - y(z.startScale(), h)) < 8) return Part::startLine;
    return std::nullopt;
}

/// Another mode, starting fresh for it (keeping smooth or linear and the starting scale).
void ZoomGraph::pick(ZoomMove::Mode m) {
    if (m == zoom_.mode) return;
    ZoomMove d = ZoomMove::starter(m, length());
    d.smooth = zoom_.smooth;
    d.from = zoom_.from;
    if (onSet) onSet(d);
}

void ZoomGraph::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::field());
    p.drawRoundedRect(QRectF(rect()), 7, 7);
    const ZoomMove z = drawn_ ? drawn_->first : zoom_;
    const double s = drawn_ ? drawn_->second : scale_;
    const QRectF g = graph();
    const double w = g.width(), h = g.height();
    p.save();
    p.translate(g.topLeft());
    // The full frame (100%), for reference.
    drawGraph(p, curve(z, s, w, h), y(1, h), w);
    for (const auto& [part, at] : dots(z, s, w, h)) drawDot(p, at, dragging_ == part);
    p.restore();
    layoutRow();
}

void ZoomGraph::mousePressEvent(QMouseEvent* e) {
    const QRectF g = graph();
    if (e->button() != Qt::LeftButton || !g.contains(e->position())) return;
    const QPointF p = e->position() - g.topLeft();
    const auto part = hit(p, zoom_, scale_, g.width(), g.height());
    if (!part) return;
    dragBounds_ = bounds();
    dragging_ = part;
    dragAxis_ = *part == Part::line || *part == Part::startLine ? std::optional<Axis>(Axis::vertical) : std::nullopt;
    pressAt_ = e->position();
    drawn_ = {zoom_, scale_};
    if (onEditing) onEditing(true);
    mouseMoveEvent(e);
}

void ZoomGraph::mouseMoveEvent(QMouseEvent* e) {
    const QRectF g = graph();
    const double w = g.width(), h = g.height();
    const QPointF p = e->position() - g.topLeft();
    if (!dragging_) {
        if (!g.contains(e->position())) { unsetCursor(); return; }
        const auto part = hit(p, zoom_, scale_, w, h);
        if (!part) unsetCursor();
        else if (*part == Part::line || *part == Part::startLine) setCursor(Qt::SizeVerCursor);
        else setCursor(Qt::SizeAllCursor);
        return;
    }
    if (!dragAxis_) {
        const double dx = std::abs(e->position().x() - pressAt_.x()), dy = std::abs(e->position().y() - pressAt_.y());
        if (dx < 4 && dy < 4) return;
        dragAxis_ = dx >= dy ? Axis::horizontal : Axis::vertical;
        setCursor(*dragAxis_ == Axis::horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor);
    }
    const bool across = *dragAxis_ == Axis::horizontal;
    auto [d, ds] = *drawn_;
    double t = std::clamp(p.x(), 0.0, w) / w * length();
    if (p.x() < 6) t = 0;
    if (p.x() > w - 6) t = length();
    t = std::round(t * fps_) / fps_;
    const double gap = 1 / fps_;
    const Part part = *dragging_;
    if (across && part == Part::p1) d.p1 = std::min(t, d.p2 - gap);
    else if (across && part == Part::p2) d.p2 = std::min(std::max(t, d.p1 + gap), d.mode == ZoomMove::Mode::inOut ? d.p3 : length());
    else if (across && part == Part::p3) d.p3 = std::max(std::min(t, d.p4 - gap), d.mode == ZoomMove::Mode::inOut ? d.p2 : 0.0);
    else if (across && part == Part::p4) d.p4 = std::max(t, d.p3 + gap);
    else if (part == Part::p1 || part == Part::p4 || part == Part::startLine) {
        const double next = scaleFromY(p.y(), h);
        d.from = std::abs(next - 1) < 1e-4 ? std::nullopt : std::optional<double>(next);
    } else {
        ds = scaleFromY(p.y(), h);
    }
    d.p1 = std::max(0.0, d.p1);
    d.p4 = std::min(length(), d.p4);
    drawn_ = {d, ds};
    update();
    if (onChange) onChange(d, ds, time(part, d));
}

void ZoomGraph::mouseReleaseEvent(QMouseEvent*) {
    if (!dragging_) return;
    if (drawn_) keptTop_ = std::max({keptTop_, step(std::max(drawn_->second, drawn_->first.startScale())), dragBounds_ ? dragBounds_->second : 0.0});
    dragging_.reset();
    dragAxis_.reset();
    drawn_.reset();
    dragBounds_.reset();
    unsetCursor();
    update();
    if (onEditing) onEditing(false);
}

// MARK: AxisGraph

AxisGraph::AxisGraph(const Clip& clip, const AxisMove& move, double target, double reach, double dimension, double sign, double fps, QWidget* parent)
    : QWidget(parent), clip_(clip), move_(move), target_(target), reach_(reach), dimension_(dimension), sign_(sign), fps_(fps) {
    setFixedHeight(pad + graphHeight + rowGap + rowHeight + pad);
    setMouseTracking(true);
    modes_ = new ShapeLabels({{int(ZoomMove::Mode::zoomIn), QStringLiteral("In"), QStringLiteral("Move from start to target")},
                              {int(ZoomMove::Mode::inOut), QStringLiteral("In/Out"), QStringLiteral("Move to target, hold, and back")},
                              {int(ZoomMove::Mode::zoomOut), QStringLiteral("Out"), QStringLiteral("Move from target back to start")}},
                             [this](int mi) {
                                 const auto next = ZoomMove::Mode(mi);
                                 if (next == move_.mode) return;
                                 AxisMove d = AxisMove::starter(next, move_.from, length());
                                 d.smooth = move_.smooth;
                                 if (onSet) onSet(d);
                             }, this);
    modes_->move(pad, pad + graphHeight + rowGap);
    modes_->setPicked(int(move.mode));
    ease_ = new EaseButtons(move.smooth, [this](bool smooth) {
        AxisMove d = move_;
        d.smooth = smooth;
        if (!(d == move_) && onSet) onSet(d);
    }, this);
    ease_->setToolTip(QString());
    from_ = new GraphField(move.mode == ZoomMove::Mode::zoomOut ? QStringLiteral("To") : QStringLiteral("From"), 38,
                           [this](const QString& t) { commitFrom(t); }, this);
    from_->setValue(display(move.from));
}

void AxisGraph::set(const Clip& clip, const AxisMove& move, double target, double reach, double sign) {
    if (dragging_) return;
    clip_ = clip;
    move_ = move;
    target_ = target;
    reach_ = reach;
    sign_ = sign;
    modes_->setPicked(int(move.mode));
    ease_->setSmooth(move.smooth);
    from_->setLabel(move.mode == ZoomMove::Mode::zoomOut ? QStringLiteral("To") : QStringLiteral("From"));
    from_->setValue(display(move.from));
    update();
}

void AxisGraph::layoutRow() {
    const int rowY = pad + graphHeight + rowGap;
    ease_->move(width() - pad - ease_->width(), rowY);
    from_->move(ease_->x() - 4 - from_->width(), rowY);
}

QRectF AxisGraph::graph() const { return QRectF(pad, pad, width() - pad * 2, graphHeight); }

/// An offset to a height on the graph (what shows as positive is up).
double AxisGraph::y(double v, double h) const {
    const double disp = sign_ * v;
    const double n = (std::clamp(disp, -span(), span()) + span()) / (2 * span());
    return 6 + (h - 12) * (1 - n);
}

/// A height on the graph to an offset, on whole pixels.
double AxisGraph::offset(double yy, double h) const {
    const double n = std::clamp(1 - (yy - 6) / (h - 12), 0.0, 1.0);
    const double disp = (n * 2 - 1) * span();
    const double px = std::round(disp * dimension_);
    return sign_ * std::clamp(px / std::max(dimension_, 1.0), -span(), span());
}

double AxisGraph::x(double t, double w) const { return std::min(std::max(5.0, t / length() * w), w - 5); }

QString AxisGraph::display(double v) const { return QString::number(int(std::round(sign_ * v * dimension_))); }

std::vector<std::pair<AxisGraph::Part, QPointF>> AxisGraph::dots(const AxisMove& m, double end, double w, double h) const {
    const double yStart = y(m.from, h), yEnd = y(end, h);
    std::vector<std::pair<Part, QPointF>> out;
    if (m.mode != ZoomMove::Mode::zoomOut) {
        out.push_back({Part::p1, QPointF(x(m.p1, w), yStart)});
        out.push_back({Part::p2, QPointF(x(m.p2, w), yEnd)});
    }
    if (m.mode != ZoomMove::Mode::zoomIn) {
        out.push_back({Part::p3, QPointF(x(m.p3, w), yEnd)});
        out.push_back({Part::p4, QPointF(x(m.p4, w), yStart)});
    }
    return out;
}

std::vector<std::pair<double, double>> AxisGraph::startSpans(const AxisMove& m) const {
    switch (m.mode) {
    case ZoomMove::Mode::zoomIn: return {{0, m.p1}};
    case ZoomMove::Mode::zoomOut: return {{m.p4, length()}};
    case ZoomMove::Mode::inOut: return {{0, m.p1}, {m.p4, length()}};
    }
    return {};
}

std::pair<double, double> AxisGraph::endSpan(const AxisMove& m) const {
    switch (m.mode) {
    case ZoomMove::Mode::zoomIn: return {m.p2, length()};
    case ZoomMove::Mode::zoomOut: return {0, m.p3};
    case ZoomMove::Mode::inOut: return {m.p2, m.p3};
    }
    return {0, 0};
}

double AxisGraph::focusTime(Part part, const AxisMove& m) const {
    switch (part) {
    case Part::p1: return m.p1;
    case Part::p2: return m.p2;
    case Part::p3: return m.p3;
    case Part::p4: return m.p4;
    case Part::startLine: return m.startTime(length());
    case Part::endLine: return m.targetTime(length());
    }
    return 0;
}

QPainterPath AxisGraph::curve(const AxisMove& m, double end, double w, double h) const {
    QPainterPath path;
    const int n = 160;
    for (int i = 0; i <= n; ++i) {
        const double u = double(i) / n * length();
        const double v = m.from + (end - m.from) * m.amount(u);
        const QPointF pt(u / length() * w, y(v, h));
        if (i == 0) path.moveTo(pt); else path.lineTo(pt);
    }
    return path;
}

std::optional<AxisGraph::Part> AxisGraph::hit(QPointF p, const AxisMove& m, double end, double w, double h) const {
    std::optional<std::pair<Part, double>> near;
    for (const auto& [part, at] : dots(m, end, w, h)) {
        const double d = std::hypot(p.x() - at.x(), p.y() - at.y());
        if (d < 10 && d < (near ? near->second : INFINITY)) near = {part, d};
    }
    if (near) return near->first;
    const auto es = endSpan(m);
    if (p.x() > x(es.first, w) && p.x() < x(es.second, w) && std::abs(p.y() - y(end, h)) < 8) return Part::endLine;
    for (const auto& [a, b] : startSpans(m))
        if (p.x() > x(a, w) && p.x() < x(b, w) && std::abs(p.y() - y(m.from, h)) < 8) return Part::startLine;
    return std::nullopt;
}

/// A typed starting pixel (or, moving out, the one it ends at), to match the clip beside it.
void AxisGraph::commitFrom(const QString& text) {
    bool ok = false;
    const double px = text.trimmed().toDouble(&ok);
    if (!ok || !std::isfinite(px) || dimension_ <= 0) return;
    AxisMove d = move_;
    d.from = sign_ * std::clamp(std::round(px * 10) / 10 / dimension_, -span(), span());
    if (!(d == move_) && onSet) onSet(d);
}

void AxisGraph::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::field());
    p.drawRoundedRect(QRectF(rect()), 7, 7);
    const AxisMove m = drawn_ ? drawn_->first : move_;
    const double end = drawn_ ? drawn_->second : target_;
    const QRectF g = graph();
    const double w = g.width(), h = g.height();
    p.save();
    p.translate(g.topLeft());
    // A dashed centre line (0) for reference.
    drawGraph(p, curve(m, end, w, h), y(0, h), w);
    for (const auto& [part, at] : dots(m, end, w, h)) drawDot(p, at, dragging_ == part);
    p.restore();
    layoutRow();
}

void AxisGraph::mousePressEvent(QMouseEvent* e) {
    const QRectF g = graph();
    if (e->button() != Qt::LeftButton || !g.contains(e->position())) return;
    const QPointF p = e->position() - g.topLeft();
    const auto part = hit(p, move_, target_, g.width(), g.height());
    if (!part) return;
    dragging_ = part;
    dragAxis_ = *part == Part::startLine || *part == Part::endLine ? std::optional<Axis>(Axis::vertical) : std::nullopt;
    pressAt_ = e->position();
    drawn_ = {move_, target_};
    if (onEditing) onEditing(true);
    mouseMoveEvent(e);
}

void AxisGraph::mouseMoveEvent(QMouseEvent* e) {
    const QRectF g = graph();
    const double w = g.width(), h = g.height();
    const QPointF p = e->position() - g.topLeft();
    if (!dragging_) {
        if (!g.contains(e->position())) { unsetCursor(); return; }
        const auto part = hit(p, move_, target_, w, h);
        if (!part) unsetCursor();
        else if (*part == Part::startLine || *part == Part::endLine) setCursor(Qt::SizeVerCursor);
        else setCursor(Qt::SizeAllCursor);
        return;
    }
    if (!dragAxis_) {
        const double dx = std::abs(e->position().x() - pressAt_.x()), dy = std::abs(e->position().y() - pressAt_.y());
        if (dx < 4 && dy < 4) return;
        dragAxis_ = dx >= dy ? Axis::horizontal : Axis::vertical;
        setCursor(*dragAxis_ == Axis::horizontal ? Qt::SizeHorCursor : Qt::SizeVerCursor);
    }
    const bool across = *dragAxis_ == Axis::horizontal;
    auto [d, end] = *drawn_;
    double t = std::clamp(p.x(), 0.0, w) / w * length();
    if (p.x() < 6) t = 0;
    if (p.x() > w - 6) t = length();
    t = std::round(t * fps_) / fps_;
    const double gap = 1 / fps_;
    const Part part = *dragging_;
    if (across && part == Part::p1) d.p1 = std::min(t, d.p2 - gap);
    else if (across && part == Part::p2) d.p2 = std::min(std::max(t, d.p1 + gap), d.mode == ZoomMove::Mode::inOut ? d.p3 : length());
    else if (across && part == Part::p3) d.p3 = std::max(std::min(t, d.p4 - gap), d.mode == ZoomMove::Mode::inOut ? d.p2 : 0.0);
    else if (across && part == Part::p4) d.p4 = std::max(t, d.p3 + gap);
    else if (part == Part::p1 || part == Part::p4 || part == Part::startLine) d.from = offset(p.y(), h);
    else end = offset(p.y(), h);
    d.p1 = std::max(0.0, d.p1);
    d.p4 = std::min(length(), d.p4);
    drawn_ = {d, end};
    update();
    if (onChange) onChange(d, end, focusTime(part, d));
}

void AxisGraph::mouseReleaseEvent(QMouseEvent*) {
    if (!dragging_) return;
    dragging_.reset();
    dragAxis_.reset();
    drawn_.reset();
    unsetCursor();
    update();
    if (onEditing) onEditing(false);
}

// MARK: LevelsGraph

LevelsGraph::LevelsGraph(std::function<void(std::optional<double>, std::optional<double>)> onChange, std::function<void(double)> onMid,
                         std::function<void()> onEnd, QWidget* parent)
    : QWidget(parent), onChange_(std::move(onChange)), onMid_(std::move(onMid)), onEnd_(std::move(onEnd)) {
    setFixedHeight(64);
    setMouseTracking(true);
}

void LevelsGraph::set(double black, double white, double mid) {
    black_ = black; white_ = white; mid_ = mid;
    update();
}

std::vector<double> LevelsGraph::histogram(const QImage& image) {
    if (image.isNull()) return {};
    const int w = 96, h = std::max(1, int(double(w) * image.height() / std::max(1, image.width())));
    const QImage small = image.scaled(w, h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation).convertToFormat(QImage::Format_RGBX8888);
    std::vector<double> bins(64, 0.0);
    for (int y = 0; y < small.height(); ++y) {
        const uchar* row = small.constScanLine(y);
        for (int x = 0; x < small.width(); ++x) {
            const double l = 0.2126 * row[x * 4] + 0.7152 * row[x * 4 + 1] + 0.0722 * row[x * 4 + 2];
            bins[std::min(63, int(l / 4))] += 1;
        }
    }
    return bins;
}

void LevelsGraph::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double w = width(), h = height();
    QPainterPath clip;
    clip.addRoundedRect(QRectF(rect()), 7, 7);
    p.setClipPath(clip);
    p.fillRect(rect(), Theme::field());
    const double top = bins_.empty() ? 0 : *std::max_element(bins_.begin(), bins_.end());
    if (top > 0) {
        QPainterPath path;
        path.moveTo(0, h);
        for (size_t i = 0; i < bins_.size(); ++i) {
            const double x = w * double(i) / double(bins_.size() - 1);
            // Square-rooted, so the quieter tones still show beside a tall peak.
            path.lineTo(x, h - h * 0.92 * std::sqrt(bins_[i] / top));
        }
        path.lineTo(w, h);
        path.closeSubpath();
        p.fillPath(path, Theme::ink(0.32));
    }
    const double bx = w * black_ / 255, wx = w * white_ / 255, mx = w * mid_ / 255;
    p.fillRect(QRectF(0, 0, bx, h), QColor(0, 0, 0, 102));
    p.fillRect(QRectF(wx, 0, w - wx, h), QColor(0, 0, 0, 102));
    p.fillRect(QRectF(bx - 0.5, 0, 1, h), Theme::textDim());
    p.fillRect(QRectF(wx - 0.5, 0, 1, h), Theme::textDim());
    QColor faint = Theme::textDim();
    faint.setAlphaF(faint.alphaF() * 0.55);
    p.fillRect(QRectF(mx - 0.5, 0, 1, h), faint);
}

std::optional<int> LevelsGraph::line(double x) const {
    const double w = std::max(1, width());
    const double d[3] = {std::abs(x - w * black_ / 255), std::abs(x - w * white_ / 255), std::abs(x - w * mid_ / 255)};
    int i = 0;
    for (int k = 1; k < 3; ++k) if (d[k] < d[i]) i = k;
    if (d[i] > 6) return std::nullopt;
    return i;
}

void LevelsGraph::mousePressEvent(QMouseEvent* e) {
    // Only from on a line, as its handle.
    grabbed_ = line(e->position().x());
    mouseMoveEvent(e);
}

void LevelsGraph::mouseMoveEvent(QMouseEvent* e) {
    if (!grabbed_) {
        setCursor(line(e->position().x()) ? Qt::SizeHorCursor : Qt::ArrowCursor);
        return;
    }
    if (!(e->buttons() & Qt::LeftButton)) return;
    const double exact = std::clamp(e->position().x() / std::max(1, width()), 0.0, 1.0) * 255;
    const double v = std::round(exact);
    switch (*grabbed_) {
    case 0: onChange_(std::min(v, 254.0), std::nullopt); break;
    case 1: onChange_(std::nullopt, std::max(v, 1.0)); break;
    default: onMid_(exact); break;
    }
}

void LevelsGraph::mouseReleaseEvent(QMouseEvent*) {
    if (grabbed_ && onEnd_) onEnd_();
    grabbed_.reset();
}

} // namespace er
