#include "AgentPresence.h"
#include "MagicShow.h"
#include <QEvent>
#include <QPainter>
#include <cmath>

namespace er {

namespace {
QPointer<AgentPresence> instance;
}

AgentPresence::AgentPresence(QWidget* window) : QWidget(window) {
    setObjectName(QStringLiteral("agentPresence"));
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setGeometry(window->rect());
    window->installEventFilter(this);
    clock_.start();
    timer_.setInterval(1000 / 30);
    connect(&timer_, &QTimer::timeout, this, &AgentPresence::tick);
}

AgentPresence* AgentPresence::shared(QWidget* window) {
    // One over the window being worked in: a cursor parked in another window starts again there.
    if (instance && instance->parentWidget() != window) {
        instance->deleteLater();
        instance = nullptr;
    }
    if (!instance && window) instance = new AgentPresence(window);
    return instance;
}

void AgentPresence::park(const QString& name, const QColor& color, QPointF at, QWidget* window) {
    if (!window) return;
    AgentPresence* p = shared(window);
    p->parked_[name] = Parked{color, at, p->now()};
    p->show();
    p->raise();
    if (!p->timer_.isActive()) p->timer_.start();
    p->update();
}

std::optional<QPointF> AgentPresence::take(const QString& name) {
    if (!instance) return std::nullopt;
    auto it = instance->parked_.find(name);
    if (it == instance->parked_.end()) return std::nullopt;
    const QPointF at = it->second.at;
    instance->parked_.erase(it);
    instance->update();
    return at;
}

QStringList AgentPresence::parked() {
    QStringList out;
    if (instance) for (const auto& [name, p] : instance->parked_) out << name;
    return out;
}

bool AgentPresence::eventFilter(QObject* o, QEvent* e) {
    if (o == parentWidget() && e->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
    return false;
}

void AgentPresence::tick() {
    const double t = now();
    for (auto it = parked_.begin(); it != parked_.end();) {
        if (t - it->second.since > linger + 0.5) it = parked_.erase(it);
        else ++it;
    }
    if (parked_.empty()) {
        timer_.stop();
        hide();
    }
    update();
}

void AgentPresence::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double t = now();
    for (const auto& [name, k] : parked_) {
        const double age = t - k.since;
        // A slow bob, so it reads as waiting rather than stuck; gone over the last half second.
        const double bob = std::sin(t * 2.2 + double(qHash(name) % 7)) * 2;
        p.setOpacity(std::clamp((linger + 0.5 - age) / 0.5, 0.0, 1.0));
        MagicShow::drawCursor(p, k.at + QPointF(0, bob), k.color, name);
    }
}

} // namespace er
