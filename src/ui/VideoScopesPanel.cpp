#include "VideoScopesPanel.h"
#include "Theme.h"
#include <QHelpEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <array>

namespace er {

namespace {
struct Scope { const char* name; const char* help; std::vector<QColor> tints; bool round; };
const std::array<Scope, 3>& all() {
    static const std::array<Scope, 3> s = {{
        {"Waveform", "Brightness across the picture, from black (0) to white (100)", {QColor(255, 255, 255)}, false},
        {"RGB Parade", "Red, green and blue across the picture. Uneven channels show a colour cast",
         {QColor(0xFF, 0x6B, 0x6B), QColor(0x5F, 0xD3, 0x8A), QColor(0x6F, 0xA8, 0xFF)}, false},
        {"Vectorscope", "Hue by direction, saturation by distance from the middle. Skin tones fall along the diagonal line", {QColor(255, 255, 255)}, true},
    }};
    return s;
}
constexpr double label = 14, gap = 4, between = 10;
} // namespace

VideoScopesPanel::VideoScopesPanel(VideoScopes& scopes, QWidget* parent) : QWidget(parent), scopes_(scopes) {
    setFixedWidth(columnWidth);
    connect(&scopes_, &VideoScopes::changed, this, qOverload<>(&QWidget::update));
}

void VideoScopesPanel::setHdr(bool hdr) {
    if (hdr == hdr_) return;
    hdr_ = hdr;
    update();
}

QRectF VideoScopesPanel::box(int i) const {
    const double each = std::max(0.0, (height() - between * 2) / 3.0);
    return QRectF(0, i * (each + between) + label + gap, width(), std::max(0.0, each - label - gap));
}

void VideoScopesPanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto* t = scopes_.traces();
    for (int i = 0; i < 3; ++i) {
        const Scope& s = all()[size_t(i)];
        const QRectF whole = box(i);
        p.setFont(Theme::font(10.5, 500));
        p.setPen(Theme::textDim());
        p.drawText(QRectF(0, whole.top() - gap - label, width(), label), Qt::AlignVCenter | Qt::AlignLeft, QString::fromUtf8(s.name));
        p.fillRect(whole, Qt::black);
        const double side = std::min(whole.width(), whole.height());
        const QRectF r = s.round ? QRectF(whole.center().x() - side / 2, whole.center().y() - side / 2, side, side) : whole;
        if (r.width() < 1 || r.height() < 1) continue;
        if (t) {
            // White on black, times its tints side by side.
            QImage img = (i == 0 ? t->waveform : i == 1 ? t->parade : t->vectorscope).convertToFormat(QImage::Format_RGB32);
            if (s.tints.size() > 1) {
                QPainter q(&img);
                q.setCompositionMode(QPainter::CompositionMode_Multiply);
                const double w = double(img.width()) / double(s.tints.size());
                for (size_t k = 0; k < s.tints.size(); ++k) q.fillRect(QRectF(double(k) * w, 0, w, img.height()), s.tints[k]);
            }
            p.drawImage(r, img);
        }
        lines(p, r, s.round);
    }
}

/// A scope's lines.
void VideoScopesPanel::lines(QPainter& p, const QRectF& r, bool round) const {
    p.save();
    p.translate(r.topLeft());
    const QSizeF size = r.size();
    p.setFont(Theme::font(8.5));
    const QColor text(255, 255, 255, 140);
    auto at = [&](const QString& s, QPointF c) {
        p.setPen(text);
        p.drawText(QRectF(c.x() - 20, c.y() - 10, 40, 20), Qt::AlignCenter, s);
    };
    QPainterPath path;
    if (round) {
        const QPointF middle(size.width() / 2, size.height() / 2);
        path.addEllipse(QRectF(QPointF(), size).adjusted(0.5, 0.5, -0.5, -0.5));
        path.moveTo(middle.x(), 0); path.lineTo(middle.x(), size.height());
        path.moveTo(0, middle.y()); path.lineTo(size.width(), middle.y());
        // Skin tones: 123° round from the right.
        path.moveTo(middle); path.lineTo(middle.x() * (1 - 0.545), middle.y() * (1 - 0.839));
        // Where each colour falls at 75%.
        struct Colour { const char* name; int r, g, b; };
        for (const Colour& c : {Colour{"R", 191, 0, 0}, Colour{"M", 191, 0, 191}, Colour{"B", 0, 0, 191}, Colour{"C", 0, 191, 191}, Colour{"G", 0, 191, 0}, Colour{"Y", 191, 191, 0}}) {
            const QPointF t = VideoScopes::target(c.r, c.g, c.b, hdr_);
            at(QString::fromLatin1(c.name), QPointF(t.x() * size.width(), t.y() * size.height()));
        }
    } else {
        for (int i = 0; i <= 4; ++i) {
            const double y = 0.5 + i * (size.height() - 1) / 4;
            path.moveTo(0, y); path.lineTo(size.width(), y);
        }
        p.setPen(text);
        p.drawText(QRectF(3, 2, 40, 14), Qt::AlignLeft | Qt::AlignTop, QStringLiteral("100"));
        p.drawText(QRectF(3, size.height() - 16, 40, 14), Qt::AlignLeft | Qt::AlignBottom, QStringLiteral("0"));
    }
    p.setPen(QPen(QColor(255, 255, 255, 46), 0.5));
    p.setBrush(Qt::NoBrush);
    p.drawPath(path);
    p.restore();
}

bool VideoScopesPanel::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip) {
        auto* h = static_cast<QHelpEvent*>(e);
        for (int i = 0; i < 3; ++i)
            if (box(i).adjusted(0, -gap - label, 0, 0).contains(h->pos())) {
                QToolTip::showText(h->globalPos(), QString::fromUtf8(all()[size_t(i)].help), this);
                return true;
            }
        QToolTip::hideText();
        return true;
    }
    return QWidget::event(e);
}

} // namespace er
