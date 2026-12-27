#include "TabStrip.h"
#include "Symbols.h"
#include "Theme.h"
#include "Workspace.h"
#include "model/Shortcuts.h"
#include <QContextMenuEvent>
#include <QHelpEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QToolTip>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace er {

namespace {
constexpr double easeTime = 130;   // ms
QFont tabFont() { return Theme::font(12.5, 500); }
QString shortcutText(ShortcutStore& keys, ShortcutAction a, const char* fallback) {
    const auto c = keys.combos(a);
    return c.empty() ? QString::fromUtf8(fallback) : c.front().display();
}
} // namespace

TabStrip::TabStrip(Workspace& w, ShortcutStore& keys, QWidget* parent) : QWidget(parent), w_(w), keys_(keys) {
    setFixedHeight(28);
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(&w_, &Workspace::tabsChanged, this, qOverload<>(&QWidget::update));
    ease_.setInterval(16);
    connect(&ease_, &QTimer::timeout, this, [this] {
        if (!drag_ || double(eased_.elapsed()) >= easeTime) ease_.stop();
        update();
    });
}

std::optional<TabStrip::TabDrag> TabStrip::TabDrag::make(const QString& source, double dx, const std::map<QString, QRectF>& frames) {
    const auto it = frames.find(source);
    if (frames.size() < 2 || it == frames.end()) return std::nullopt;
    const QRectF start = it->second;
    TabDrag d;
    d.source = source;
    double lo = start.left(), hi = start.right();
    for (const auto& [_, f] : frames) { lo = std::min(lo, f.left()); hi = std::max(hi, f.right()); }
    const double shift = std::min(hi - start.right(), std::max(lo - start.left(), dx));
    d.offsets[source] = shift;
    const double gap = start.width() + spacing;
    d.target = source;
    double furthest = 0;
    for (const auto& [slot, frame] : frames) {
        const double distance = shift > 0 ? frame.center().x() - start.right() : start.left() - frame.center().x();
        if (!(distance > 0 && distance < std::abs(shift))) continue;
        d.offsets[slot] = shift > 0 ? -gap : gap;
        if (distance > furthest) {
            d.target = slot;
            furthest = distance;
        }
    }
    return d;
}

double TabStrip::offset(const QString& slot) const {
    if (!drag_) return 0;
    auto of = [&slot](const std::map<QString, double>& m) { const auto i = m.find(slot); return i == m.end() ? 0.0 : i->second; };
    const double to = of(drag_->offsets);
    if (slot == drag_->source || !eased_.isValid()) return to;
    const double t = std::min(1.0, double(eased_.elapsed()) / easeTime);
    const double k = t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t);
    return of(from_) + (to - of(from_)) * k;
}

void TabStrip::setDrag(std::optional<TabDrag> d) {
    if (d && (!drag_ || drag_->target != d->target)) {
        // The gap moved: the neighbours ease there from where they are.
        std::map<QString, double> now;
        if (drag_) for (int i = 0; i < w_.count(); ++i) now[w_.slot(i)] = offset(w_.slot(i));
        from_ = std::move(now);
        eased_.start();
        ease_.start();
    }
    drag_ = std::move(d);
    if (!drag_) { ease_.stop(); eased_.invalidate(); from_.clear(); }
    update();
}

/// A tab as wide as it would like: 13 before its name, the dot, room for × (kept on every closable tab, so a tab
/// doesn't change width as it's hovered), and 6 after (13 without ×).
double TabStrip::idealWidth(int i, bool closable) const {
    double w = 13 + QFontMetricsF(tabFont()).horizontalAdvance(w_.title(i));
    if (w_.showsUnsaved(i)) w += 6 + 5;
    if (closable) w += 6 + 16 + 6; else w += 13;
    return std::ceil(w);
}

TabStrip::Layout TabStrip::layout() const {
    Layout L;
    const int n = w_.count();
    const double width = this->width();
    const bool single = n == 1;
    // The tabs that fit, keeping the one in front, and the rest for the menu.
    std::vector<int> shown(static_cast<size_t>(n));
    std::iota(shown.begin(), shown.end(), 0);
    const double per = minTab + spacing;
    double x0 = 0;
    if (double(n) * per + plusWidth > width) {
        const int fit = std::max(1, int((width - plusWidth - moreWidth - 4) / per));
        const int front = w_.activeIndex();
        // The last ones show, unless the one in front is further left: then the run ending at it.
        int from = std::max(0, n - fit);
        if (front < from) from = std::max(0, front - fit + 1);
        shown.clear();
        for (int i = from; i < std::min(n, from + fit); ++i) shown.push_back(i);
        for (int i = 0; i < n; ++i) if (std::find(shown.begin(), shown.end(), i) == shown.end()) L.hidden.push_back(i);
        // "6 more tabs ⌄", first.
        const QString label = QStringLiteral("%1 more tab%2").arg(L.hidden.size()).arg(L.hidden.size() == 1 ? QString() : QStringLiteral("s"));
        const double mw = std::ceil(12 + QFontMetricsF(tabFont()).horizontalAdvance(label) + 5 + 9 + 12);
        L.more = QRectF(0, 0, mw, height());
        x0 = mw + 4;
    }
    // Each as wide as it would like up to a limit, + after them. Short of room, the widest give way first, down to an
    // equal share each.
    std::vector<double> ideal;
    std::vector<bool> closable;
    for (int i : shown) {
        const bool c = !single || !w_.isBlank(i);
        closable.push_back(c);
        ideal.push_back(std::min(maxTab, idealWidth(i, c)));
    }
    std::vector<double> out = ideal;
    double room = width - x0 - plusWidth - spacing * double(shown.size());
    std::vector<size_t> left(shown.size());
    std::iota(left.begin(), left.end(), 0);
    std::stable_sort(left.begin(), left.end(), [&](size_t a, size_t b) { return ideal[a] < ideal[b]; });
    while (!left.empty()) {
        const size_t i = left.front();
        const double share = room / double(left.size());
        if (ideal[i] <= share) {
            room -= ideal[i];
            left.erase(left.begin());
        } else {
            for (size_t j : left) out[j] = std::max(minTab, share);
            break;
        }
    }
    double x = x0;
    for (size_t k = 0; k < shown.size(); ++k) {
        const QRectF box(x, 0, out[k], height());
        const QRectF close(box.right() - 6 - 16, box.center().y() - 8, 16, 16);
        L.items.push_back({shown[k], box, close, closable[k]});
        x += out[k] + spacing;
    }
    L.plus = QRectF(x, (height() - 26) / 2.0, plusWidth, 26);
    return L;
}

std::vector<TabStrip::Item> TabStrip::items() const { return layout().items; }
QRectF TabStrip::plusBox() const { return layout().plus; }
QRectF TabStrip::moreBox() const { return layout().more; }
int TabStrip::hiddenCount() const { return int(layout().hidden.size()); }

void TabStrip::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const Layout L = layout();
    const bool single = w_.count() == 1;
    const QFont f = tabFont();
    if (!L.hidden.empty()) {
        const bool hover = L.more.contains(mouse_);
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::ink(hover ? 0.08 : 0.04));
        p.drawRoundedRect(L.more, L.more.height() / 2, L.more.height() / 2);
        const QColor col = hover ? Theme::text() : Theme::textDim();
        const QString label = QStringLiteral("%1 more tab%2").arg(L.hidden.size()).arg(L.hidden.size() == 1 ? QString() : QStringLiteral("s"));
        p.setFont(f);
        p.setPen(col);
        const double tw = QFontMetricsF(f).horizontalAdvance(label);
        p.drawText(QRectF(L.more.left() + 12, 0, tw + 1, height()), Qt::AlignVCenter | Qt::AlignLeft, label);
        Symbols::draw(p, QStringLiteral("chevron.down"), QPointF(L.more.left() + 12 + tw + 5 + 4.5, height() / 2.0), 9, col, 600);
    }
    auto draw = [&](const Item& it, bool moving) {
        const bool active = it.index == w_.activeIndex();
        // While one moves, it's the only one under the pointer.
        const bool hovering = drag_ ? moving : it.box.contains(mouse_);
        const bool showsClose = it.closable && (single ? hovering : active || hovering);
        QColor fill = Qt::transparent;
        if (moving) fill = Theme::raised();
        else if (!single) fill = active ? Theme::ink(0.13) : hovering ? Theme::ink(0.06) : QColor(Qt::transparent);
        if (fill.alpha() > 0) {
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawRoundedRect(it.box, it.box.height() / 2, it.box.height() / 2);
        }
        const bool dot = w_.showsUnsaved(it.index);
        const double right = it.closable ? it.close.left() - 6 : it.box.right() - 13;
        const double textRight = right - (dot ? 6 + 5 : 0);
        p.setFont(f);
        p.setPen(active && !single ? Theme::text() : Theme::textDim());
        const QString name = QFontMetricsF(f).elidedText(w_.title(it.index), Qt::ElideRight, std::max(0.0, textRight - it.box.left() - 13));
        const double nw = QFontMetricsF(f).horizontalAdvance(name);
        p.drawText(QRectF(it.box.left() + 13, 0, nw + 1, height()), Qt::AlignVCenter | Qt::AlignLeft, name);
        if (dot) {
            p.setPen(Qt::NoPen);
            p.setBrush(active ? Theme::textDim() : Theme::textFaint());
            p.drawEllipse(QPointF(it.box.left() + 13 + nw + 6 + 2.5, height() / 2.0), 2.5, 2.5);
        }
        if (showsClose) {
            const bool overClose = !drag_ && it.close.contains(mouse_);
            if (overClose) {
                p.setPen(Qt::NoPen);
                p.setBrush(Theme::ink(0.12));
                p.drawEllipse(it.close);
            }
            Symbols::draw(p, QStringLiteral("xmark"), it.close.center(), 8, overClose ? Theme::text() : Theme::textDim(), 700);
        }
    };
    // The one being dragged last, over the others.
    for (const bool moving : {false, true}) {
        for (const Item& it : L.items) {
            const QString slot = w_.slot(it.index);
            if ((drag_ && drag_->source == slot) != moving) continue;
            p.save();
            p.translate(offset(slot), 0);
            draw(it, moving);
            p.restore();
        }
    }
    const bool plusHover = L.plus.contains(mouse_);
    if (plusHover) {
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::ink(0.08));
        p.drawEllipse(L.plus);
    }
    Symbols::draw(p, QStringLiteral("plus"), L.plus.center(), 11.5, plusHover ? Theme::text() : Theme::textDim(), 500);
}

void TabStrip::mouseMoveEvent(QMouseEvent* e) {
    mouse_ = e->position();
    if (pressing_ && onLabel_ && (e->buttons() & Qt::LeftButton)) {
        const QPointF by = mouse_ - pressAt_;
        // Dragged at all, it's no longer a click.
        if (moved_ || std::hypot(by.x(), by.y()) >= 4) {
            moved_ = true;
            QToolTip::hideText();
            std::map<QString, QRectF> frames;
            for (const Item& it : layout().items) frames[w_.slot(it.index)] = it.box;
            setDrag(w_.canReorderTabs() ? TabDrag::make(pressed_, by.x(), frames) : std::nullopt);
            return;
        }
    }
    update();
}

void TabStrip::leaveEvent(QEvent*) {
    mouse_ = QPointF(-1, -1);
    update();
}

void TabStrip::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) { e->ignore(); return; }
    const Layout L = layout();
    const QPointF at = e->position();
    if (L.plus.contains(at)) { w_.newTab(); return; }
    if (!L.hidden.empty() && L.more.contains(at)) {
        // The tabs that don't fit, to pick from.
        QMenu menu(this);
        for (int i : L.hidden) menu.addAction(w_.title(i) + (w_.showsUnsaved(i) ? QStringLiteral(" •") : QString()), this, [this, i] { w_.select(i); });
        menu.exec(mapToGlobal(QPoint(int(L.more.left()), int(L.more.bottom()) + 2)));
        return;
    }
    for (const Item& it : L.items) {
        if (!it.box.contains(at)) continue;
        if (it.closable && it.close.contains(at)) { pressedClose_ = true; return; }
        // Picked when it's let go, so one behind can be moved without coming to the front.
        pressed_ = w_.slot(it.index);
        pressing_ = true;
        moved_ = false;
        pressAt_ = at;
        // Drags start on the name, leaving × its own.
        onLabel_ = at.x() < (it.closable ? it.close.left() : it.box.right());
        return;
    }
    // The space after +: the title strip's (it moves the window).
    e->ignore();
}

void TabStrip::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    auto find = [this](const QString& s) { for (int k = 0; k < w_.count(); ++k) if (w_.slot(k) == s) return k; return -1; };
    if (pressing_) {
        pressing_ = false;
        mouse_ = e->position();
        const auto drop = drag_;
        setDrag(std::nullopt);
        if (moved_) {
            if (drop) w_.moveTab(find(drop->source), find(drop->target));
            return;
        }
        for (const Item& it : layout().items)
            if (w_.slot(it.index) == pressed_ && it.box.contains(e->position())) { w_.select(it.index); return; }
        return;
    }
    if (!pressedClose_) return;
    pressedClose_ = false;
    for (const Item& it : layout().items)
        if (it.close.contains(e->position()) && it.box.contains(e->position())) { w_.close(it.index); return; }
}

void TabStrip::contextMenuEvent(QContextMenuEvent* e) {
    for (const Item& it : layout().items) {
        if (!it.box.contains(e->pos())) continue;
        const int i = it.index;
        const QString s = w_.slot(i);
        QMenu menu(this);
        // By slot: closing one tab moves the others along.
        auto find = [this, s] { for (int k = 0; k < w_.count(); ++k) if (w_.slot(k) == s) return k; return -1; };
        menu.addAction(QStringLiteral("Close Tab"), this, [this, find] { w_.close(find()); });
        if (w_.count() > 1) menu.addAction(QStringLiteral("Close Other Tabs"), this, [this, find] { w_.closeOthers(find()); });
        menu.exec(e->globalPos());
        return;
    }
}

bool TabStrip::event(QEvent* e) {
    if (e->type() == QEvent::ToolTip && drag_) return true;
    if (e->type() == QEvent::ToolTip) {
        auto* h = static_cast<QHelpEvent*>(e);
        const Layout L = layout();
        QString tip;
        if (L.plus.contains(h->pos())) tip = QStringLiteral("New Tab (%1)").arg(shortcutText(keys_, ShortcutAction::new_, "Ctrl+N"));
        for (const Item& it : L.items) {
            if (!it.box.contains(h->pos())) continue;
            if (it.closable && it.close.contains(h->pos())) tip = QStringLiteral("Close Tab (%1)").arg(shortcutText(keys_, ShortcutAction::closeTab, "Ctrl+W"));
            else tip = w_.openPath(it.index).isEmpty() ? w_.title(it.index) : w_.openPath(it.index);
        }
        if (tip.isEmpty()) QToolTip::hideText(); else QToolTip::showText(h->globalPos(), tip, this);
        return true;
    }
    return QWidget::event(e);
}

} // namespace er
