// MagicShow.swift, its core: Magic's edits played on the timeline by cursors instead of all at once. The whole show
// is planned before it starts (MagicShow.schedule): every edit goes to the cursor that can get there first, after
// the edits it waits for and a moment's thought, and the swarm is then stretched to last about seven seconds (the
// first steps play in real time, so the edit begins the moment the thinking scene hands over). Cursors swing out of
// the Magic button on a curve, glide between jobs on gentle bends, wait just off a control when they're early, take
// hold and drag or click: a trim's edge, a move, a level and a fade follow them, a title is typed a letter at a time, a
// clip being placed is carried as its picture, and a transition is picked from a right-click menu. Each cursor's tag
// says what it's doing, and the timeline lights what it holds (edges, handles, snap lines, the blade's line). Grades
// are made on cards stacked over the Inspector (a "Color" panel), and the clip is graded as its card leaves.
//
// Local Magic is a swarm of 14 to 64 coloured cursors leaving the button as they're needed; it zooms the timeline out
// to the finished cut as they fly home. An AI agent connected over MCP is one cursor in its own colour, at four times
// the pace, its name on its tag; a click or key skips to the end. The project changes live and the whole show is one
// undo step; Esc (or Stop) puts everything back. Off in Settings › Magic › Show Magic at work, or with no timeline on
// screen, the edit is made at once.
#pragma once
#include "MagicPlan.h"
#include "ui/TimelineCanvas.h"
#include <QColor>
#include <QElapsedTimer>
#include <QPainter>
#include <QPointer>
#include <QRandomGenerator>
#include <QTimer>
#include <QWidget>

namespace er {

class Controller;

class MagicShow : public QWidget {
    Q_OBJECT
public:
    /// An AI app's one cursor: its name and colour, and where it was parked after its last edit (AgentPresence).
    struct Performer { QString name; QColor color; std::optional<QPointF> start = std::nullopt; };
    /// A cursor: the arrow in its colour, outlined, a tag beside it (its name, or what it's doing; none: no tag).
    static void drawCursor(QPainter& p, QPointF at, const QColor& color, const QString& tag, double press = 1.0);
    /// Settings › Magic › Show Magic at work (on unless turned off).
    static bool animated();
    static bool running();
    /// Plays a plan (or makes it at once when it can't be shown). `done` runs when it's over, with whether it was
    /// finished (false: stopped, everything put back).
    static void play(Controller& c, const MagicPlan& plan, std::function<void(bool)> done, std::optional<Performer> performer = std::nullopt);
    /// Stop (Esc or the Magic button): mid-edit, everything the cursors did is put back.
    static void stopAll();
    /// A colour for an agent, by name (Claude's orange, ChatGPT's green, else one of a few).
    static QColor color(const QString& who);
    /// How slow things are at a moment in the show: it starts unhurried and gets quicker (MagicShow.tempo).
    static double tempo(double t) { return 0.72 + 1.1 * std::exp(-t / 0.8); }
    /// The swarm is stretched to last about this long.
    static constexpr double targetLength = 7.0;

    /// The slider a grade card has for a key: where along its track a value sits, from 0 to 1.
    static double knobFraction(MagicGradeKey key, double v);
    /// What a grade card's slider shows: "+0.40" for exposure, "+12" for the others.
    static QString knobText(MagicGradeKey key, double v);
    /// For tests, of the show playing now: the Inspector's grade cards showing, by clip; what the cursors' tags say;
    /// whether a clip is being carried or a transition menu is open; the timeline's zoom when it started; how long the
    /// show is planned to take, in its own seconds and on the clock.
    static std::vector<Uuid> cardsShown();
    static QStringList tags();
    static bool carrying();
    static bool menuOpen();
    static double startZoom();
    static double plannedLength();
    static double wallLength();
    /// Where the cursors are now, for tests.
    static std::vector<QPointF> cursorPositions();

protected:
    void paintEvent(QPaintEvent*) override;
    bool eventFilter(QObject* o, QEvent* e) override;

private:
    MagicShow(Controller& c, TimelineCanvas* canvas, const MagicPlan& plan, std::function<void(bool)> done, std::optional<Performer> performer);
    ~MagicShow() override;
    /// One edit's turn: who makes it, when it sets off, when the drag or click starts and ends; where the cursor takes
    /// hold and lets go (pinned as the drag starts), and where it waits if it's early.
    struct Slot {
        int task = 0;
        int agent = 0;
        double travelStart = 0, start = 0, end = 0;
        std::optional<QPointF> grab, release, hover;
    };
    struct Agent {
        QColor color;
        std::vector<int> jobs;
        double birth = 0, angle = 0, speed = 1;
        /// When it heads back to the button, and when it's gone.
        double home = 0, gone = 0;
    };
    /// A clip's grade card, in the Inspector while its grade is made.
    struct Card {
        Uuid clip;
        int row = 0;
        QString name;
        std::optional<ColorGrade> before;
        std::vector<int> jobs;
        double appear = 0, vanish = 0;
    };
    /// A cursor at a moment: where, its tag, pressed or not, how it shows, and what it carries or has open.
    struct Frame {
        bool shown = false;
        QPointF pos;
        QString label;
        bool pressed = false;
        double opacity = 1, scale = 1;
        /// A clip being placed: its picture's frame, and the media it's from.
        std::optional<QRectF> ghost;
        std::optional<Uuid> ghostAsset;
        /// A transition menu: where it was opened, how open, whether the choice is lit, which it is.
        std::optional<QPointF> menuAt;
        double menuOpen = 0;
        bool menuPicked = false;
        int menuKind = 0;
    };
    static bool isGradeCard(const MagicEdit& e) { return e.kind == MagicEdit::Kind::grade || e.kind == MagicEdit::Kind::look; }
    const MagicEdit& edit(int slot) const { return plan_.tasks[size_t(slots_[size_t(slot)].task)].edit; }
    void schedule();
    double paceAt(double t) const { return performer_ || few_ ? 0.85 : tempo(t); }
    Frame frame(int agent, double t);
    std::pair<QPointF, QPointF> points(int slot, bool cache = true);
    QPointF hoverPoint(int slot, const Agent& a);
    QPointF onScreen(QPointF p) const;
    QPointF travelControl(QPointF a, QPointF b, const Agent& agent, bool first) const;
    static QPointF bezier(QPointF a, QPointF c, QPointF b, double u);
    QRectF inspectorRect() const;
    QRectF cardFrame(const Card& c) const;
    QSizeF cardSize() const;
    double knobX(const Card& c, MagicGradeKey key, double v) const;
    void drawCard(QPainter& p, const Card& c, double t);
    void drawCarried(QPainter& p, const Frame& f, const Agent& a);
    void drawMenu(QPainter& p, const Frame& f, const Agent& a);
    /// Where a cursor takes hold and lets go for an edit (MagicShow.computePoints), in this overlay's coordinates.
    std::pair<QPointF, QPointF> computePoints(const MagicEdit& e) const;
    std::optional<QRectF> clipRect(const Clip& c) const;
    std::optional<QRectF> clipRect(const Uuid& id) const;
    std::optional<Clip> clipNow(const Uuid& id) const;
    double windowX(double time) const;
    QRectF timelineRect() const;
    QRectF tileRect(const std::optional<Uuid>& asset) const;
    TimelineCanvas::MagicMarks marks(double t) const;
    void fastForward();
    void step();
    void finish(bool finished);
    void flashViewer(double t);
    /// The show's clock: an AI's single cursor runs at four times the swarm's pace (MagicShow.agentSpeed); the swarm
    /// is stretched after its first steps.
    double now() const {
        const double r = clock_.elapsed() / 1000.0 * (performer_ ? 4.0 : 1.0);
        return (r <= quickEnd_ ? r : quickEnd_ + (r - quickEnd_) / stretch_) + skip_;
    }
    double wall() const { return clock_.elapsed() / 1000.0; }
    Controller& c_;
    QPointer<TimelineCanvas> canvas_;
    MagicPlan plan_;
    std::function<void(bool)> done_;
    std::optional<Performer> performer_;
    std::vector<Slot> slots_;
    std::vector<int> order_;
    std::vector<Agent> agents_;
    std::map<Uuid, Card> cards_;
    std::map<Uuid, Clip> staged_;
    Project final_;
    QRandomGenerator rng_;
    QPointF spawn_;
    bool few_ = false;
    double workEnd_ = 0, showEnd_ = 0, quickEnd_ = 0, stretch_ = 1, skip_ = 0;
    std::pair<double, double> backdropSpan_{0, 0};
    double startPPS_ = 0;
    double lastFlash_ = 0.7;
    int flashIndex_ = -1;
    bool flashed_ = false;
    /// What the project was last built from: how many edits had started, any mid-drag, how many cards had left.
    std::tuple<size_t, bool, size_t> built_{size_t(-1), false, 0};
    QTimer timer_;
    QElapsedTimer clock_;
    double endedAt_ = -1;
};

} // namespace er
