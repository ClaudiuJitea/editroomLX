#include "ExportProgress.h"
#include "Controller.h"
#include "Symbols.h"
#include "Theme.h"
#include "Widgets.h"
#include "model/Timecode.h"
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QVBoxLayout>
#include <algorithm>

namespace er {

namespace {
const QColor green = QColor(0x3D, 0xDC, 0x97);
const QColor red = QColor(0xFF, 0x7A, 0x6B);

bool anyFailed(const ExportQueue& q) {
    return std::any_of(q.items().begin(), q.items().end(), [](const auto& i) { return i.status == ExportQueue::Status::failed; });
}
bool anyDone(const ExportQueue& q) {
    return std::any_of(q.items().begin(), q.items().end(), [](const auto& i) { return i.status == ExportQueue::Status::done; });
}

/// The status icon at the start of a row (the running one a small ring filling up).
class StatusIcon : public QWidget {
public:
    StatusIcon(ExportQueue::Status s, double progress) : status_(s), progress_(progress) { setFixedSize(16, 16); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QPointF c(8, 8);
        switch (status_) {
        case ExportQueue::Status::running: {
            p.setPen(QPen(Theme::ink(0.15), 2));
            p.drawEllipse(c, 6, 6);
            p.setPen(QPen(Theme::accent(), 2, Qt::SolidLine, Qt::RoundCap));
            p.drawArc(QRectF(2, 2, 12, 12), 90 * 16, -int(360 * 16 * std::clamp(progress_, 0.0, 1.0)));
            break;
        }
        case ExportQueue::Status::waiting: Symbols::draw(p, QStringLiteral("clock"), c, 13, Theme::textDim()); break;
        case ExportQueue::Status::done: Symbols::draw(p, QStringLiteral("checkmark.circle.fill"), c, 14, green); break;
        case ExportQueue::Status::failed: Symbols::draw(p, QStringLiteral("exclamationmark.triangle.fill"), c, 13, red); break;
        case ExportQueue::Status::cancelled: Symbols::draw(p, QStringLiteral("xmark.circle"), c, 13, Theme::textFaint()); break;
        }
    }
private:
    ExportQueue::Status status_;
    double progress_;
};
} // namespace

ExportProgressPill::ExportProgressPill(ExportQueue& queue, QWidget* parent) : QAbstractButton(parent), queue_(queue) {
    setObjectName(QStringLiteral("exportPill"));
    setCursor(Qt::PointingHandCursor);
    setToolTip(QStringLiteral("Exports"));
    setFixedHeight(28);
    connect(&queue_, &ExportQueue::changed, this, &ExportProgressPill::refresh);
    connect(this, &QAbstractButton::clicked, this, [this] {
        if (list_ && list_->isVisible()) list_->close();
        else openList();
    });
    refresh();
}

QString ExportProgressPill::status() const {
    if (queue_.current()) {
        const QString pct = QStringLiteral("%1%").arg(int(queue_.progress() * 100));
        const auto left = queue_.timeLeft();
        return left ? pct + QStringLiteral("  ·  ") + Timecode::shortString(*left) + QStringLiteral(" left") : pct;
    }
    if (anyFailed(queue_)) return QStringLiteral("Export failed");
    if (anyDone(queue_)) return QStringLiteral("Exported");
    return QStringLiteral("Cancelled");
}

QSize ExportProgressPill::sizeHint() const {
    const bool running = queue_.current() != nullptr;
    const QFont f = running ? Theme::mono(10) : Theme::font(11.5, 500);
    int w = 11 + (running ? 72 : 14) + 8 + QFontMetrics(f).horizontalAdvance(status()) + 11;
    if (const int n = queue_.waiting(); n > 0) w += 8 + QFontMetrics(Theme::mono(10)).horizontalAdvance(QStringLiteral("+%1").arg(n));
    return {w, 28};
}

void ExportProgressPill::refresh() {
    setVisible(!queue_.items().empty());
    setFixedWidth(sizeHint().width());
    update();
}

void ExportProgressPill::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    p.setBrush(underMouse() ? Theme::hover() : Theme::field());
    p.drawRoundedRect(QRectF(rect()), height() / 2.0, height() / 2.0);
    double x = 11;
    const double cy = height() / 2.0;
    const QString text = status();
    if (queue_.current()) {
        p.setBrush(Theme::ink(0.12));
        p.drawRoundedRect(QRectF(x, cy - 2, 72, 4), 2, 2);
        p.setBrush(Theme::accent());
        p.drawRoundedRect(QRectF(x, cy - 2, std::max(4.0, 72 * queue_.progress()), 4), 2, 2);
        x += 72 + 8;
        p.setFont(Theme::mono(10));
        p.setPen(Theme::text());
        p.drawText(QRectF(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, text);
        x += QFontMetrics(p.font()).horizontalAdvance(text);
    } else {
        QString symbol = QStringLiteral("xmark.circle");
        QColor colour = Theme::textFaint(), ink = Theme::textDim();
        if (anyFailed(queue_)) symbol = QStringLiteral("exclamationmark.triangle.fill"), colour = red, ink = Theme::text();
        else if (anyDone(queue_)) symbol = QStringLiteral("checkmark.circle.fill"), colour = green, ink = Theme::text();
        Symbols::draw(p, symbol, QPointF(x + 7, cy), 13, colour);
        x += 14 + 8;
        p.setFont(Theme::font(11.5, 500));
        p.setPen(ink);
        p.drawText(QRectF(x, 0, width() - x, height()), Qt::AlignVCenter | Qt::AlignLeft, text);
        x += QFontMetrics(p.font()).horizontalAdvance(text);
    }
    if (const int n = queue_.waiting(); n > 0) {
        p.setFont(Theme::mono(10));
        p.setPen(Theme::textDim());
        p.drawText(QRectF(x + 8, 0, width() - x - 8, height()), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("+%1").arg(n));
    }
}

QString ExportProgressPill::detail(const ExportQueue& queue, const ExportQueue::Item& item) {
    const ExportSettings& s = item.settings;
    QString kind;
    switch (s.format) {
    case ExportSettings::Format::wav: kind = QStringLiteral("WAV"); break;
    case ExportSettings::Format::fcpxml: kind = QStringLiteral("FCPXML"); break;
    case ExportSettings::Format::mp4:
        kind = QStringLiteral("%1 · %2p").arg(ExportSettings::label(s.codec)).arg(s.renderSize(item.project).second);
        break;
    }
    switch (item.status) {
    case ExportQueue::Status::running: return kind + QStringLiteral(" · %1%").arg(int(queue.progress() * 100));
    case ExportQueue::Status::waiting: return kind + QStringLiteral(" · waiting");
    case ExportQueue::Status::done: return kind + QStringLiteral(" · ") + item.loudnessNote().value_or(QStringLiteral("done"));
    case ExportQueue::Status::failed: return item.message;
    case ExportQueue::Status::cancelled: return kind + QStringLiteral(" · cancelled");
    }
    return kind;
}

void ExportProgressPill::openList() {
    auto* l = new ExportList(queue_, window());
    l->setAttribute(Qt::WA_DeleteOnClose);
    list_ = l;
    queue_.setHoldOpen(true);
    l->adjustSize();
    // Under the pill, its middle under the pill's (the popover's arrow edge), kept on the window.
    QPoint at = mapToGlobal(QPoint(width() / 2 - l->width() / 2, height() + 6));
    l->move(at);
    l->show();
}

ExportList::ExportList(ExportQueue& queue, QWidget* parent) : QFrame(parent, Qt::Popup), queue_(queue) {
    setObjectName(QStringLiteral("exportList"));
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral("#exportList { background: %1; border: 1px solid %2; border-radius: 8px; }")
                      .arg(Theme::panel().name(), Theme::stroke().name(QColor::HexArgb)));
    setFixedWidth(300);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    connect(&queue_, &ExportQueue::changed, this, &ExportList::rebuild);
    rebuild();
}

void ExportList::hideEvent(QHideEvent* e) {
    queue_.setHoldOpen(false);
    QFrame::hideEvent(e);
}

void ExportList::rebuild() {
    auto* v = static_cast<QVBoxLayout*>(layout());
    while (QLayoutItem* item = v->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }
    const auto& items = queue_.items();
    for (auto it = items.rbegin(); it != items.rend(); ++it) {
        const ExportQueue::Item& item = *it;
        auto* row = new QWidget;
        row->setMinimumHeight(46);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(12, 0, 12, 0);
        h->setSpacing(10);
        h->addWidget(new StatusIcon(item.status, queue_.progress()));
        auto* texts = new QVBoxLayout;
        texts->setSpacing(2);
        auto* name = new QLabel;
        name->setFont(Theme::font(11.5, 500));
        name->setText(QFontMetrics(name->font()).elidedText(item.name(), Qt::ElideMiddle, 200));
        texts->addWidget(name);
        auto* detail = new QLabel(ExportProgressPill::detail(queue_, item));
        detail->setObjectName(QStringLiteral("exportDetail"));
        detail->setFont(Theme::font(10));
        detail->setWordWrap(true);
        detail->setMaximumWidth(200);
        detail->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::textFaint().name()));
        texts->addWidget(detail);
        h->addLayout(texts, 1);
        const Uuid id = item.id;
        const QString path = item.path;
        if (item.status == ExportQueue::Status::running || item.status == ExportQueue::Status::waiting) {
            auto* cancel = new IconButton(QStringLiteral("xmark"), 22, QStringLiteral("Cancel"));
            cancel->setObjectName(QStringLiteral("exportCancel"));
            connect(cancel, &QAbstractButton::clicked, this, [this, id] { queue_.cancel(id); });
            h->addWidget(cancel);
        } else if (item.status == ExportQueue::Status::done) {
            auto* show = new IconButton(QStringLiteral("magnifyingglass"), 22, QStringLiteral("Show in File Manager"));
            show->setObjectName(QStringLiteral("exportShow"));
            connect(show, &QAbstractButton::clicked, this, [path] { Controller::showInFileManager(path); });
            h->addWidget(show);
        }
        v->addWidget(row);
        v->addWidget(new Hairline(Qt::Horizontal));
    }
    const bool finished = std::any_of(items.begin(), items.end(), [](const auto& i) {
        return i.status != ExportQueue::Status::running && i.status != ExportQueue::Status::waiting;
    });
    if (finished) {
        auto* clear = new QPushButton(QStringLiteral("Clear Finished"));
        clear->setObjectName(QStringLiteral("exportClear"));
        clear->setFlat(true);
        clear->setCursor(Qt::PointingHandCursor);
        clear->setFont(Theme::font(11.5, 500));
        clear->setStyleSheet(QStringLiteral("QPushButton { color: %1; background: transparent; border: none; padding: 12px; text-align: left; }")
                                 .arg(Theme::textDim().name()));
        connect(clear, &QPushButton::clicked, this, [this] { queue_.clearFinished(); });
        v->addWidget(clear);
    }
    if (items.empty()) {
        close();
        return;
    }
    adjustSize();
}

} // namespace er
