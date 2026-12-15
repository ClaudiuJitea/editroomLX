// AgentPresence.swift: connected AI apps' cursors while they're between edits. Each waits where it last worked, with
// its name, bobbing gently so it reads as waiting rather than stuck, and fades away after a while without a call;
// its next edit starts from there.
#pragma once
#include <QColor>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <map>
#include <optional>

namespace er {

class AgentPresence : public QWidget {
    Q_OBJECT
public:
    /// How long a cursor waits for its agent's next call, in seconds.
    static constexpr double linger = 12.0;
    /// Leaves an agent's cursor at a point in `window` (from its top-left).
    static void park(const QString& name, const QColor& color, QPointF at, QWidget* window);
    /// Takes an agent's cursor back for its next edit; where it was, if it's still around.
    static std::optional<QPointF> take(const QString& name);
    /// The agents waiting now, by name (for tests).
    static QStringList parked();
protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;
private:
    explicit AgentPresence(QWidget* window);
    static AgentPresence* shared(QWidget* window);
    void tick();
    struct Parked { QColor color; QPointF at; double since = 0; };
    std::map<QString, Parked> parked_;
    QTimer timer_;
    QElapsedTimer clock_;
    double now() const { return clock_.elapsed() / 1000.0; }
};

} // namespace er
