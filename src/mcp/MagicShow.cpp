#include "MagicShow.h"
#include "ui/SourcePreview.h"
#include "AgentPresence.h"
#include "MagicThinking.h"
#include "ui/Controller.h"
#include "ui/Theme.h"
#include "ui/TimelineCanvas.h"
#include "ui/LibraryPanel.h"
#include "editor/TimelineLayout.h"
#include <QFileInfo>
#include <limits>
#include <QApplication>
#include <QKeyEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <cmath>
#include <numeric>
#include <set>

namespace er {

namespace {
QPointer<MagicShow> currentShow;
double easeOut(double x) { return 1 - std::pow(1 - std::clamp(x, 0.0, 1.0), 3); }
double inOut(double x) { return MagicEdit::easeInOut(std::clamp(x, 0.0, 1.0)); }
}

bool MagicShow::animated() { return QSettings().value(QStringLiteral("magicShowWork"), true).toBool(); }
bool MagicShow::running() { return !currentShow.isNull(); }

QColor MagicShow::color(const QString& who) {
    const QString w = who.toLower();
    if (w.contains(QLatin1String("claude"))) return QColor(0xD9, 0x77, 0x57);
    if (w.contains(QLatin1String("chatgpt")) || w.contains(QLatin1String("codex")) || w.contains(QLatin1String("openai"))) return QColor(0x10, 0xA3, 0x7F);
    static const QColor palette[] = {QColor(0x5B, 0x8D, 0xEF), QColor(0xC0, 0x6C, 0xE0), QColor(0xE0, 0xB0, 0x3C), QColor(0x3C, 0xC0, 0xC0)};
    return palette[qHash(w) % 4];
}

void MagicShow::play(Controller& c, const MagicPlan& plan, std::function<void(bool)> done, std::optional<Performer> performer) {
    TimelineCanvas* canvas = TimelineCanvas::current();
    if (!animated() || running() || plan.tasks.empty() || !canvas || !canvas->isVisible() || !canvas->window()->isVisible()) {
        // The edit at once: one undo step, the timeline fitted to it.
        const Project result = plan.result();
        c.model().mutate([&](Project& q) { q = result; });
        if (!performer) c.model().zoomToFit();
        if (done) done(true);
        return;
    }
    currentShow = new MagicShow(c, canvas, plan, std::move(done), std::move(performer));
}

void MagicShow::stopAll() {
    if (auto* t = MagicThinking::current()) t->cancel();
    if (currentShow) currentShow->finish(false);
}

MagicShow::MagicShow(Controller& c, TimelineCanvas* canvas, const MagicPlan& plan, std::function<void(bool)> done, std::optional<Performer> performer)
    : QWidget(canvas->window()), c_(c), canvas_(canvas), plan_(performer ? plan : plan.inSteps()), done_(std::move(done)), performer_(performer) {
    // Magic's own edits in the steps a person would take, a cursor each; an AI's are played as they came.
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setAttribute(Qt::WA_NoSystemBackground);
    setGeometry(parentWidget()->rect());
    rng_.seed(quint32(plan_.tasks.size()));
    EditorModel& m = c_.model();
    m.pause();
    m.setSelection({});
    // The pictures wait until the show is over: the timeline changes every frame.
    m.setRebuildSuspended(true);
    // Every clip as it first appears (dropped, or cut off by the blade), and the finished cut.
    final_ = plan_.base;
    for (const auto& task : plan_.tasks) {
        task.edit.apply(final_);
        for (const auto& cl : final_.clips) if (!staged_.count(cl.id)) staged_[cl.id] = cl;
    }
    m.live([&](Project& q) { q = plan_.base; }, false);
    if (!performer) {
        // Laid out for the coming cut before anything lands (MagicShow.fit): every track in view, as long as the
        // longest it gets on the way there. An AI's edits happen on the timeline as the person left it.
        double total = std::max({final_.duration(), plan_.base.duration(), 4.0});
        for (const auto& task : plan_.tasks)
            if (task.edit.kind == MagicEdit::Kind::place)
                for (const auto& cl : task.edit.clips) total = std::max(total, cl.start + cl.duration);
        const double tracks = double(plan_.base.videoTracks.size() + plan_.base.audioTracks.size());
        const double fit = (m.rowsVisible() - TimelineLayout::fixedHeight - TimelineLayout::captionSpace(plan_.base) - 8) / std::max(1.0, tracks) - TimelineLayout::gap;
        m.setView(std::nullopt, std::nullopt, std::nullopt, std::min(62.0, fit));
        m.setView((m.view().viewWidth - 60) / total, 0.0);
        m.centerRows();
    }
    startPPS_ = m.view().pps;
    // From the Magic button (or where an AI's cursor was parked).
    spawn_ = performer && performer->start ? *performer->start : QPointF(width() - 140.0, 26.0);
    for (auto* b : parentWidget()->findChildren<QWidget*>(QStringLiteral("magicButton")))
        if (b->isVisible() && !(performer && performer->start)) { spawn_ = QPointF(b->mapTo(parentWidget(), b->rect().center())); break; }
    schedule();
    qApp->installEventFilter(this);
    clock_.start();
    connect(&timer_, &QTimer::timeout, this, &MagicShow::step);
    timer_.start(16);
    show();
    raise();
    step();
}

MagicShow::~MagicShow() { qApp->removeEventFilter(this); }

void MagicShow::schedule() {
    // Hands every edit to a cursor (MagicShow.schedule). Cursors leave the button one at a time, each as it's needed,
    // and each takes the next edit it can reach soonest, so they work and finish independently.
    const auto& tasks = plan_.tasks;
    const size_t n = tasks.size();
    const QRectF insp = inspectorRect();
    // Grade cards take turns in the Inspector's places.
    std::vector<double> rowFree(size_t(std::max(2, int((insp.height() - 60) / (96 + 6)))), 0.0);
    std::map<Uuid, int> cardLeft;
    std::map<Uuid, double> cardLast;
    for (const auto& t : tasks) if (isGradeCard(t.edit) && t.edit.clip) cardLeft[*t.edit.clip] += 1;
    few_ = n <= 6;
    const int count = performer_ ? 1 : std::min(64, std::max(14, int(double(n) / 2.4)));
    auto rnd = [&] { return rng_.generateDouble(); };
    for (int i = 0; i < count; ++i) {
        Agent a;
        a.color = performer_ ? performer_->color : QColor::fromHsvF(std::fmod(i * 0.61803398875, 1.0), 0.68, 0.97);
        // Out of the button one after another: slowly at first, then faster, never quite evenly.
        a.birth = std::max(0.0, 2.4 * std::pow(double(i) / count, 0.7) + (rnd() - 0.5) * 0.12);
        a.angle = rnd() * 2 * M_PI;
        // Each cursor moves at its own pace.
        a.speed = 0.65 + rnd() * 0.7;
        if (performer_) { a.birth = 0; a.speed = 1; }
        agents_.push_back(a);
    }
    // The first step or two start at once and at full speed, so the edit begins the moment the thinking scene hands
    // over.
    std::set<size_t> quick;
    if (!performer_) {
        std::vector<size_t> first;
        for (size_t i = 0; i < n; ++i) if (tasks[i].after.empty() && !isGradeCard(tasks[i].edit)) first.push_back(i);
        std::stable_sort(first.begin(), first.end(), [&](size_t a, size_t b) { return tasks[a].delay < tasks[b].delay; });
        for (size_t k = 0; k < std::min<size_t>(2, first.size()); ++k) quick.insert(first[k]);
    }
    for (size_t k = 0; k < std::min<size_t>(2, agents_.size()); ++k) agents_[k].speed = std::max(1.0, agents_[k].speed);
    // Each edit gets a moment's thought before it starts, so cursors don't move in step; the cursors on one grade card
    // think together and keep their tight stagger.
    std::map<Uuid, double> cardThought;
    std::vector<double> think(n, 0);
    for (size_t i = 0; i < n; ++i) {
        const MagicEdit& e = tasks[i].edit;
        if (isGradeCard(e) && e.clip) {
            auto it = cardThought.find(*e.clip);
            think[i] = it != cardThought.end() ? it->second : (cardThought[*e.clip] = rnd() * 0.35);
        } else {
            think[i] = performer_ || quick.count(i) ? 0 : std::pow(rnd(), 1.5) * 0.45;
        }
    }
    std::vector<double> freeAt(static_cast<size_t>(count), 0.0);
    for (int a = 0; a < count; ++a) freeAt[size_t(a)] = agents_[size_t(a)].birth;
    std::vector<QPointF> pos(size_t(count), spawn_);
    std::vector<bool> used(size_t(count), false);
    std::vector<double> end(n, -1);
    std::set<size_t> remaining;
    for (size_t i = 0; i < n; ++i) remaining.insert(i);
    double firstDone = 0;
    auto travel = [&](int a, QPointF from, QPointF to, double at, bool fast) {
        const double d = std::hypot(to.x() - from.x(), to.y() - from.y());
        return std::min(0.65, std::max(0.14, d / (2200 * agents_[size_t(a)].speed / (fast ? 1 : paceAt(at)))));
    };
    while (!remaining.empty()) {
        std::optional<std::pair<size_t, double>> best;
        for (size_t i : remaining) {
            const MagicTask& task = tasks[i];
            bool ok = true;
            double ready = 0;
            for (int a : task.after) {
                if (a < 0 || size_t(a) >= n) continue;
                if (end[size_t(a)] < 0) { ok = false; break; }
                ready = std::max(ready, end[size_t(a)]);
            }
            if (!ok) continue;
            ready += (quick.count(i) ? 0 : task.delay) + think[i];
            if (isGradeCard(task.edit) && task.edit.clip) {
                // Waits for its card to be in the Inspector, or for a place to open up.
                if (auto it = cards_.find(*task.edit.clip); it != cards_.end()) ready = std::max(ready, it->second.appear + 0.18 + task.delay);
                else ready = std::max(ready, *std::min_element(rowFree.begin(), rowFree.end()) + 0.18 + task.delay);
            }
            if (!best || ready < best->second) best = std::make_pair(i, ready);
        }
        if (!best) break;
        const auto [ti, ready] = *best;
        const MagicEdit& e = tasks[ti].edit;
        if (isGradeCard(e) && e.clip && !cards_.count(*e.clip)) {
            const size_t j = size_t(std::min_element(rowFree.begin(), rowFree.end()) - rowFree.begin());
            Card card;
            card.clip = *e.clip;
            card.row = int(j);
            card.appear = std::max(rowFree[j], ready - 0.18 - tasks[ti].delay);
            const Clip* cl = final_.clip(card.clip);
            card.name = cl ? final_.name(*cl) : QStringLiteral("Clip");
            if (const Clip* was = plan_.base.clip(card.clip)) card.before = was->grade;
            cards_[card.clip] = card;
            rowFree[j] = std::numeric_limits<double>::infinity();
        }
        const auto [grab, release] = computePoints(e);
        // The cursor that can get there first; a cursor already out beats a new one.
        int pick = 0;
        double pickStart = std::numeric_limits<double>::infinity(), pickTravel = 0;
        for (int a = 0; a < count; ++a) {
            const double tr = travel(a, pos[size_t(a)], grab, freeAt[size_t(a)], quick.count(ti) > 0);
            const double start = std::max(ready, freeAt[size_t(a)] + tr);
            const bool better = start < pickStart - 1e-6 || (std::abs(start - pickStart) <= 1e-6 && used[size_t(a)] && !used[size_t(pick)]);
            if (better) { pick = a; pickStart = start; pickTravel = tr; }
        }
        const double perform = e.performTime() * (quick.count(ti) ? 1 : paceAt(pickStart))
            * (performer_ ? 1 : isGradeCard(e) ? 0.85 + rnd() * 0.3 : 0.7 + rnd() * 0.8);
        const double finish = pickStart + perform;
        if (quick.count(ti)) firstDone = std::max(firstDone, finish);
        Slot s;
        s.task = int(ti);
        s.agent = pick;
        s.travelStart = pickStart - pickTravel;
        s.start = pickStart;
        s.end = finish;
        slots_.push_back(s);
        const int si = int(slots_.size()) - 1;
        agents_[size_t(pick)].jobs.push_back(si);
        freeAt[size_t(pick)] = finish + 0.03;
        pos[size_t(pick)] = release;
        used[size_t(pick)] = true;
        end[ti] = finish;
        remaining.erase(ti);
        if (isGradeCard(e) && e.clip) {
            Card& card = cards_[*e.clip];
            card.jobs.push_back(si);
            cardLast[*e.clip] = std::max(cardLast[*e.clip], finish);
            if (--cardLeft[*e.clip] == 0) {
                // Done: it leaves for its clip, and the next card can take its place.
                card.vanish = cardLast[*e.clip] + 0.12;
                rowFree[size_t(card.row)] = card.vanish + 0.18;
            }
        }
    }
    order_.resize(slots_.size());
    std::iota(order_.begin(), order_.end(), 0);
    std::stable_sort(order_.begin(), order_.end(), [&](int a, int b) { return slots_[size_t(a)].start < slots_[size_t(b)].start; });
    workEnd_ = 0.06;
    for (const auto& s : slots_) workEnd_ = std::max(workEnd_, s.end + 0.06);
    // Each cursor goes home once it has nothing left to do. An AI's cursor stays put.
    double gone = workEnd_;
    for (auto& a : agents_) {
        if (a.jobs.empty()) continue;
        a.birth = slots_[size_t(a.jobs.front())].travelStart;
        const double r = rnd();
        a.home = performer_ ? std::numeric_limits<double>::infinity() : slots_[size_t(a.jobs.back())].end + 0.08 + r * 0.12;
        a.gone = performer_ ? std::numeric_limits<double>::infinity() : a.home + 0.42;
        if (!performer_) gone = std::max(gone, a.gone);
    }
    showEnd_ = (performer_ ? workEnd_ : gone) + 0.05;
    if (!cards_.empty()) {
        double first = std::numeric_limits<double>::infinity(), last = 0;
        for (const auto& [id, c] : cards_) { first = std::min(first, c.appear); last = std::max(last, c.vanish); }
        backdropSpan_ = {first - 0.15, last + 0.3};
    }
    // Stretched to last about targetLength, but not the first steps: those play in real time. A few cursors (an AI's
    // small edit, a clip added) aren't stretched: that only slowed one cursor down, the trip home included.
    quickEnd_ = std::min(showEnd_, firstDone);
    stretch_ = performer_ || few_ || showEnd_ <= quickEnd_ ? 1 : std::max(1.0, (targetLength - quickEnd_) / (showEnd_ - quickEnd_));
}

bool MagicShow::eventFilter(QObject*, QEvent* e) {
    if (e->type() == QEvent::Resize && parentWidget()) setGeometry(parentWidget()->rect());
    if (endedAt_ >= 0) return false;
    // An AI's edits from outside: any click or key skips to the end (its edit stands).
    if (performer_ && (e->type() == QEvent::KeyPress || e->type() == QEvent::MouseButtonPress)) {
        if (e->spontaneous()) { fastForward(); return true; }
        return false;
    }
    if (e->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(e)->key() == Qt::Key_Escape) { finish(false); return true; }
    return false;
}

void MagicShow::fastForward() {
    const double t = now();
    if (t >= workEnd_) return;
    skip_ += workEnd_ - t;
    // Everyone heads home together.
    for (auto& a : agents_) if (a.home > workEnd_) { a.home = workEnd_ + 0.02; a.gone = a.home + 0.42; }
    showEnd_ = workEnd_ + 0.42 + 0.1;
}

// MARK: Grade cards

double MagicShow::knobFraction(MagicGradeKey key, double v) {
    const double lo = key == MagicGradeKey::exposure ? -2 : key == MagicGradeKey::contrast ? -50 : -100;
    return std::clamp((v - lo) / (-2 * lo), 0.0, 1.0);
}

QString MagicShow::knobText(MagicGradeKey key, double v) {
    if (key == MagicGradeKey::exposure) return QString::asprintf("%+.2f", v);
    return QString::asprintf("%+.0f", std::abs(v) < 0.5 ? 0.0 : v);
}

std::vector<Uuid> MagicShow::cardsShown() {
    std::vector<Uuid> out;
    if (!currentShow) return out;
    const double t = currentShow->now();
    for (const auto& [id, c] : currentShow->cards_) if (t >= c.appear && t < c.vanish + 0.16) out.push_back(id);
    return out;
}

QStringList MagicShow::tags() {
    QStringList out;
    if (!currentShow) return out;
    const double t = currentShow->now();
    for (size_t a = 0; a < currentShow->agents_.size(); ++a)
        if (const Frame f = currentShow->frame(int(a), t); f.shown && !f.label.isEmpty()) out << f.label;
    return out;
}

bool MagicShow::carrying() {
    if (!currentShow) return false;
    const double t = currentShow->now();
    for (size_t a = 0; a < currentShow->agents_.size(); ++a) if (currentShow->frame(int(a), t).ghost) return true;
    return false;
}

bool MagicShow::menuOpen() {
    if (!currentShow) return false;
    const double t = currentShow->now();
    for (size_t a = 0; a < currentShow->agents_.size(); ++a) if (currentShow->frame(int(a), t).menuAt) return true;
    return false;
}

std::vector<QPointF> MagicShow::cursorPositions() {
    std::vector<QPointF> out;
    if (!currentShow) return out;
    const double t = currentShow->now();
    for (size_t a = 0; a < currentShow->agents_.size(); ++a) if (const Frame f = currentShow->frame(int(a), t); f.shown) out.push_back(f.pos);
    return out;
}

double MagicShow::startZoom() { return currentShow ? currentShow->startPPS_ : 0; }
double MagicShow::plannedLength() { return currentShow ? currentShow->showEnd_ : 0; }

double MagicShow::wallLength() {
    if (!currentShow) return 0;
    const MagicShow& s = *currentShow;
    const double t = s.showEnd_;
    const double r = t <= s.quickEnd_ ? t : s.quickEnd_ + (t - s.quickEnd_) * s.stretch_;
    return r / (s.performer_ ? 4.0 : 1.0);
}

QRectF MagicShow::inspectorRect() const {
    for (auto* w : parentWidget()->findChildren<QWidget*>(QStringLiteral("inspector")))
        if (w->isVisible() && w->width() > 100) return QRectF(w->mapTo(parentWidget(), QPoint(0, 0)), w->size());
    const double timelineTop = canvas_ ? canvas_->mapTo(parentWidget(), QPoint(0, 0)).y() : height() - 300;
    return QRectF(width() - 320, 52, 320, std::max(300.0, timelineTop - 60));
}

QSizeF MagicShow::cardSize() const { return QSizeF(inspectorRect().width() - 24, 96); }

QRectF MagicShow::cardFrame(const Card& c) const {
    // Its place in the Inspector's stack.
    const QRectF insp = inspectorRect();
    const QSizeF size = cardSize();
    return QRectF(insp.left() + 12, insp.top() + 52 + c.row * (size.height() + 6), size.width(), size.height());
}

double MagicShow::knobX(const Card& c, MagicGradeKey key, double v) const {
    const double track = cardFrame(c).width() - 84 - 46;
    return 84 + knobFraction(key, v) * track;
}

// MARK: Geometry

double MagicShow::windowX(double time) const {
    if (!canvas_) return 0;
    return canvas_->mapTo(parentWidget(), QPointF(canvas_->x(time), 0)).x();
}

QRectF MagicShow::timelineRect() const {
    if (!canvas_) return QRectF(0, height() - 300, width(), 300);
    return QRectF(canvas_->mapTo(parentWidget(), QPointF(0, 0)), QSizeF(canvas_->size()));
}

std::optional<Clip> MagicShow::clipNow(const Uuid& id) const {
    if (const Clip* c = c_.model().project().clip(id)) return *c;
    if (auto it = staged_.find(id); it != staged_.end()) return it->second;
    return std::nullopt;
}

std::optional<QRectF> MagicShow::clipRect(const Clip& c) const {
    if (!canvas_) return std::nullopt;
    auto r = canvas_->rect(c);
    if (!r) r = canvas_->rect(c, final_);
    if (!r) return std::nullopt;
    return QRectF(canvas_->mapTo(parentWidget(), r->topLeft()), r->size());
}

std::optional<QRectF> MagicShow::clipRect(const Uuid& id) const {
    if (auto c = clipNow(id)) return clipRect(*c);
    return std::nullopt;
}

QRectF MagicShow::tileRect(const std::optional<Uuid>& asset) const {
    MediaGrid* grid = nullptr;
    for (auto* g : parentWidget()->findChildren<MediaGrid*>()) if (g->isVisible()) { grid = g; break; }
    // The list of Media items, as much of it as is in view.
    QRectF list(0, 80, 250, 400);
    if (grid) {
        const QRectF seen = grid->visibleRegion().boundingRect();
        if (!seen.isEmpty()) list = QRectF(grid->mapTo(parentWidget(), seen.topLeft()), seen.size());
    }
    // A title comes from the Text button.
    if (!asset) {
        for (auto* b : parentWidget()->findChildren<QWidget*>(QStringLiteral("addText")))
            if (b->isVisible()) return QRectF(b->mapTo(parentWidget(), QPointF(0, 0)), QSizeF(b->size()));
        return QRectF(list.right() - 90, list.top() - 70, 26, 26);
    }
    std::optional<QRectF> r;
    bool below = true;
    if (grid) {
        const auto& items = grid->items();
        int at = -1, lastShown = -1;
        for (size_t i = 0; i < items.size(); ++i) {
            const auto& it = items[i];
            if (it.folder) continue;
            const QRectF pic = it.picture.isEmpty() ? it.rect : it.picture;
            const QRectF mapped(grid->mapTo(parentWidget(), pic.topLeft()), pic.size());
            if (list.contains(mapped.center())) lastShown = int(i);
            if (it.asset.id == *asset) { r = mapped; at = int(i); }
        }
        // In sight: its own picture.
        if (r && list.contains(r->center())) return *r;
        below = r ? r->center().y() > list.center().y() : at > lastShown;
    }
    // Out of sight: from the middle of the list's top or bottom edge, whichever side it's scrolled past.
    const QSizeF size(64, 36);
    return QRectF(list.center().x() - size.width() / 2, below ? list.bottom() - size.height() + 6 : list.top() + 20, size.width(), size.height());
}

std::pair<QPointF, QPointF> MagicShow::computePoints(const MagicEdit& e) const {
    const QRectF tl = timelineRect();
    QPointF grab = tl.center(), release = grab;
    auto x = [&](double t) { return windowX(t); };
    auto finalRect = [&](const Uuid& id) -> std::optional<QRectF> {
        const Clip* c = final_.clip(id);
        if (!c || !canvas_) return std::nullopt;
        auto r = canvas_->rect(*c, final_);
        if (!r) return std::nullopt;
        return QRectF(canvas_->mapTo(parentWidget(), r->topLeft()), r->size());
    };
    switch (e.kind) {
    case MagicEdit::Kind::place: {
        const QRectF tile = tileRect(e.asset);
        grab = tile.center();
        if (!e.clips.empty()) if (auto r = clipRect(e.clips.front())) release = QPointF(r->left() + std::min(r->width(), 260.0) * 0.3, r->center().y());
        break;
    }
    case MagicEdit::Kind::trimHead:
    case MagicEdit::Kind::trimTail:
        if (!e.ids.empty()) if (auto r = clipRect(e.ids.front())) {
            grab = QPointF(x(e.from), r->center().y());
            release = QPointF(x(e.to), r->center().y());
        }
        break;
    case MagicEdit::Kind::move:
        if (!e.ids.empty()) if (auto c = clipNow(e.ids.front())) if (auto r = clipRect(*c)) {
            Clip moved = *c;
            moved.start = e.to;
            if (auto it = e.tracks.find(c->id); it != e.tracks.end()) moved.trackID = it->second;
            const double dx = x(c->start + c->duration / 2) - x(e.from + c->duration / 2);
            grab = QPointF(r->center().x() - dx, r->center().y());
            if (auto r2 = clipRect(moved)) release = r2->center();
        }
        break;
    case MagicEdit::Kind::gain:
        if (e.clip) if (auto r = clipRect(*e.clip)) {
            const double px = r->left() + std::min(r->width() * 0.5, 70.0);
            grab = QPointF(px, r->top() + TimelineCanvas::magicGainNorm(e.from) * r->height());
            release = QPointF(px, r->top() + TimelineCanvas::magicGainNorm(e.to) * r->height());
        }
        break;
    case MagicEdit::Kind::fadeIn:
        if (e.clip) if (auto c = clipNow(*e.clip)) if (auto r = clipRect(*c)) {
            grab = QPointF(r->left() + 6, r->top() + 8);
            release = QPointF(std::max(r->left() + 6, x(c->start + e.to)), r->top() + 8);
        }
        break;
    case MagicEdit::Kind::fadeOut:
        if (e.clip) if (auto c = clipNow(*e.clip)) if (auto r = clipRect(*c)) {
            grab = QPointF(r->right() - 6, r->top() + 8);
            release = QPointF(std::min(r->right() - 6, x(c->end() - e.to)), r->top() + 8);
        }
        break;
    case MagicEdit::Kind::look:
    case MagicEdit::Kind::grade:
        if (e.clip) {
            if (auto it = cards_.find(*e.clip); it != cards_.end()) {
                const Card& card = it->second;
                const QRectF f = cardFrame(card);
                if (e.kind == MagicEdit::Kind::look) {
                    grab = release = QPointF(f.left() + 119, f.top() + 35);
                } else {
                    const int k = int(e.key);
                    const double y = f.top() + 54 + k * 15;
                    const Clip* now = c_.model().project().clip(*e.clip);
                    grab = QPointF(f.left() + knobX(card, e.key, MagicEdit::gradeValue(now ? now->grade : std::nullopt, e.key)), y);
                    release = QPointF(f.left() + knobX(card, e.key, e.to), y);
                }
            } else if (auto r = finalRect(*e.clip)) {
                grab = release = QPointF(r->center().x(), tl.top() - 160);
            }
        }
        break;
    case MagicEdit::Kind::transition:
        // Right-clicks the cut, then picks the transition from the menu.
        if (e.clip) if (auto r = clipRect(*e.clip)) {
            grab = QPointF(r->left(), r->center().y());
            release = grab + QPointF(62, 20 + 21 * int(e.transition.kind));
        }
        break;
    case MagicEdit::Kind::blade:
        if (!e.ids.empty()) if (auto r = clipRect(e.ids.front())) grab = release = QPointF(x(e.at), r->center().y());
        break;
    case MagicEdit::Kind::remove:
        if (!e.ids.empty()) if (auto r = clipRect(e.ids.front())) grab = release = r->center();
        break;
    case MagicEdit::Kind::change:
        // A click on the clip, or for the sequence, on the Inspector.
        if (e.clip) {
            if (auto r = clipRect(*e.clip)) grab = QPointF(r->left() + std::min(r->width() / 2, 80.0), r->center().y());
        } else {
            const QRectF insp = inspectorRect();
            grab = QPointF(insp.center().x(), insp.top() + 60);
        }
        release = grab;
        break;
    case MagicEdit::Kind::type:
        if (e.clip) if (auto r = clipRect(*e.clip)) grab = release = QPointF(r->left() + std::min(r->width() / 2, 60.0), r->center().y());
        break;
    }
    // Kept in the window.
    auto inside = [&](QPointF p) { return QPointF(std::clamp(p.x(), 4.0, width() - 4.0), std::clamp(p.y(), 4.0, height() - 4.0)); };
    return {inside(grab), inside(release)};
}

TimelineCanvas::MagicMarks MagicShow::marks(double t) const {
    TimelineCanvas::MagicMarks m;
    for (int i : order_) {
        const Slot& s = slots_[size_t(i)];
        if (t < s.start || t >= s.end + 0.12) continue;
        const MagicEdit& e = edit(i);
        const double u = std::min(1.0, (t - s.start) / std::max(0.01, s.end - s.start));
        const bool live = t < s.end;
        auto all = [&](IdSet& into) { for (const auto& id : e.ids) into.insert(id); };
        switch (e.kind) {
        case MagicEdit::Kind::place:
            if (!live) for (const auto& c : e.clips) m.selected.insert(c.id);
            break;
        case MagicEdit::Kind::trimHead:
            all(m.selected);
            if (live) all(m.left);
            if (live && u > 0.7 && !e.ids.empty()) m.snaps.push_back({e.to, e.ids.front()});
            break;
        case MagicEdit::Kind::trimTail:
            all(m.selected);
            if (live) all(m.right);
            if (live && u > 0.7 && !e.ids.empty()) m.snaps.push_back({e.to, e.ids.front()});
            break;
        case MagicEdit::Kind::move:
            all(m.selected);
            if (live && u > 0.6 && !e.ids.empty()) m.snaps.push_back({e.to, e.ids.front()});
            break;
        case MagicEdit::Kind::blade:
            if (live) for (const auto& id : e.ids) m.cuts.push_back({e.at, id});
            break;
        case MagicEdit::Kind::remove: all(m.selected); break;
        case MagicEdit::Kind::type:
        case MagicEdit::Kind::transition:
            if (e.clip) m.selected.insert(*e.clip);
            break;
        case MagicEdit::Kind::gain:
            if (e.clip) { m.selected.insert(*e.clip); if (live) m.gain.insert(*e.clip); }
            break;
        case MagicEdit::Kind::fadeIn:
            if (e.clip) { m.selected.insert(*e.clip); if (live) m.fadeIn.insert(*e.clip); }
            break;
        case MagicEdit::Kind::fadeOut:
            if (e.clip) { m.selected.insert(*e.clip); if (live) m.fadeOut.insert(*e.clip); }
            break;
        case MagicEdit::Kind::change:
            if (e.clip) m.selected.insert(*e.clip);
            break;
        case MagicEdit::Kind::look:
        case MagicEdit::Kind::grade:
            break;
        }
    }
    return m;
}

// MARK: Paths

std::pair<QPointF, QPointF> MagicShow::points(int i, bool cache) {
    Slot& s = slots_[size_t(i)];
    if (s.grab && s.release) return {*s.grab, *s.release};
    const auto pr = computePoints(edit(i));
    if (cache) { s.grab = pr.first; s.release = pr.second; }
    return pr;
}

QPointF MagicShow::onScreen(QPointF p) const {
    // Keeps a curve's control point in the window: the curve stays inside the triangle its ends and control point
    // make, so it never leaves the screen.
    return QPointF(std::clamp(p.x(), 12.0, std::max(12.0, width() - 12.0)), std::clamp(p.y(), 40.0, std::max(40.0, height() - 12.0)));
}

QPointF MagicShow::travelControl(QPointF a, QPointF b, const Agent& agent, bool first) const {
    if (first) {
        // Swings out of the button toward its target, curving one way or the other.
        const double dx = b.x() - a.x(), dy = b.y() - a.y();
        const double turn = (agent.angle > M_PI ? 0.6 : -0.6) * (0.6 + 0.4 * std::sin(agent.angle * 3));
        return onScreen(QPointF(a.x() + (dx * std::cos(turn) - dy * std::sin(turn)) * 0.45, a.y() + (dx * std::sin(turn) + dy * std::cos(turn)) * 0.45));
    }
    // Between jobs, a gentle bend one way or the other.
    const QPointF mid = (a + b) / 2;
    const double bend = std::fmod(agent.angle, 0.7) > 0.35 ? 0.16 : -0.16;
    return onScreen(QPointF(mid.x() - (b.y() - a.y()) * bend, mid.y() + (b.x() - a.x()) * bend));
}

QPointF MagicShow::hoverPoint(int i, const Agent& a) {
    // Where a cursor that's early waits: just off the control, from where things will be.
    Slot& s = slots_[size_t(i)];
    if (s.hover) return *s.hover;
    const QPointF g = points(i, false).first;
    s.hover = QPointF(g.x() + std::cos(a.angle) * 28, g.y() - 22 + std::sin(a.angle) * 12);
    return *s.hover;
}

QPointF MagicShow::bezier(QPointF a, QPointF c, QPointF b, double u) {
    const double v = 1 - u;
    return a * (v * v) + c * (2 * v * u) + b * (u * u);
}

MagicShow::Frame MagicShow::frame(int ai, double t) {
    // Where a cursor is at a moment, what its tag says, and what it carries or has open (MagicShow.drawAgents).
    Frame f;
    const Agent& a = agents_[size_t(ai)];
    if (a.jobs.empty() || t < a.birth || t >= a.gone) return f;
    f.shown = true;
    const double work = std::min(t, a.home);
    const double pop = performer_ && performer_->start ? 1.0 : easeOut((t - a.birth) / 0.12);
    const double out = t > a.home ? inOut((t - a.home) / 0.42) : 0;
    const QPointF dir(std::cos(a.angle), std::sin(a.angle));
    QPointF pos = spawn_;
    // The edit it's on: the first it hasn't finished, or its last.
    size_t k = a.jobs.size() - 1;
    for (size_t j = 0; j < a.jobs.size(); ++j) if (slots_[size_t(a.jobs[j])].end > work) { k = j; break; }
    const int i = a.jobs[k];
    const Slot s = slots_[size_t(i)];
    const MagicEdit& e = edit(i);
    // A cursor's first trip starts the moment it leaves the button.
    const double prevEnd = k > 0 ? slots_[size_t(a.jobs[k - 1])].end : s.travelStart - 0.03;
    const QPointF prev = k > 0 ? points(a.jobs[k - 1]).second : spawn_;
    const double leave = k > 0 ? prevEnd + 0.03 : std::max(prevEnd + 0.03, s.travelStart);
    const double approach = 0.14;
    const bool early = s.start - leave > s.start - s.travelStart + 0.3;
    if (work >= s.end) {
        pos = points(i).second;
        if (work - s.end < 0.12) f.label = e.tagLabel();
    } else if (work < leave) {
        pos = prev;
    } else if (work < s.start - approach && early) {
        // Early: heads over, then waits just off the control.
        const QPointF hover = hoverPoint(i, a);
        if (work < leave + 0.3) {
            pos = bezier(prev, travelControl(prev, hover, a, k == 0), hover, inOut((work - leave) / 0.3));
        } else {
            const double w = work * 6 + a.angle * 3;
            pos = hover + QPointF(std::sin(w) * 3, std::cos(w * 0.8) * 3);
        }
        f.label = e.tagLabel();
    } else if (work < s.start) {
        // Aims at where the control is now; it's pinned down when the drag starts, as what it's heading for may
        // still be moving. Otherwise it sets off when it needs to, at its own pace.
        const QPointF grab = points(i, false).first;
        const QPointF from = early ? hoverPoint(i, a) : prev;
        const double t0 = early ? s.start - approach : std::max(leave, s.travelStart);
        const double u = inOut((work - t0) / std::max(0.01, s.start - t0));
        pos = bezier(from, early ? (from + grab) / 2 : travelControl(from, grab, a, k == 0), grab, u);
        f.label = e.tagLabel();
    } else {
        const auto [grab, release] = points(i);
        const double raw = std::clamp((work - s.start) / std::max(0.01, s.end - s.start), 0.0, 1.0);
        double u = inOut(raw);
        if (e.kind == MagicEdit::Kind::transition) {
            // Right-click, the menu opens, slide down to the choice, click.
            u = inOut((raw - 0.3) / 0.45);
            if (raw < 0.9) {
                f.menuAt = grab;
                f.menuOpen = std::min(1.0, raw / 0.15);
                f.menuPicked = raw > 0.6;
                f.menuKind = int(e.transition.kind);
            }
        }
        pos = grab + (release - grab) * u;
        f.label = e.tagLabel(raw);
        f.pressed = true;
        if (e.kind == MagicEdit::Kind::place) {
            const QRectF tile = tileRect(e.asset);
            const std::optional<QRectF> target = e.clips.empty() ? std::nullopt : clipRect(e.clips.front());
            const QRectF to = target.value_or(tile);
            const double w = tile.width() + (std::min(to.width(), 260.0) - tile.width()) * u;
            const double h = tile.height() + (to.height() - tile.height()) * u;
            f.ghost = QRectF(pos.x() - w * 0.3, pos.y() - h / 2, w, h);
            f.ghostAsset = e.asset;
        }
    }
    if (performer_) f.label = f.label.isEmpty() ? performer_->name : performer_->name + QStringLiteral(" · ") + f.label;
    if (out > 0) {
        // Back into the button.
        const QPointF ctrl = onScreen((pos + spawn_) / 2 + dir * 120);
        pos = bezier(pos, ctrl, spawn_, out);
        f.label.clear();
    }
    f.pos = pos;
    const double fade = out > 0.6 ? (1 - out) / 0.4 : 1;
    f.opacity = std::min(1.0, pop * 2) * fade;
    f.scale = (0.45 + 0.55 * pop) * (1 - 0.5 * out) * (f.pressed ? 0.88 : 1);
    return f;
}

// MARK: Frames

void MagicShow::step() {
    if (endedAt_ >= 0) {
        if (wall() - endedAt_ > 0.35) {
            timer_.stop();
            hide();
            deleteLater();
        }
        update();
        return;
    }
    if (!canvas_) { finish(true); return; }
    const double t = now();
    // The project at this moment: every edit applied as far as it has got. A clip's grade changes once its whole card
    // is done (each new grade means re-grading its pictures). Built only when something moved.
    size_t started = 0, cardsIn = 0;
    bool moving = false;
    for (int i : order_) if (t >= slots_[size_t(i)].start) { ++started; moving |= t < slots_[size_t(i)].end && !isGradeCard(edit(i)); }
    for (const auto& [id, card] : cards_) if (t >= card.vanish - 0.1) ++cardsIn;
    const auto built = std::make_tuple(started, moving, cardsIn);
    if (moving || built != built_) {
        built_ = built;
        Project p = plan_.base;
        for (int i : order_) {
            const Slot& s = slots_[size_t(i)];
            if (t < s.start || isGradeCard(edit(i))) continue;
            edit(i).apply(p, (t - s.start) / std::max(0.01, s.end - s.start));
        }
        for (const auto& [id, card] : cards_) if (t >= card.vanish - 0.1) for (int i : card.jobs) edit(i).apply(p);
        c_.model().live([&](Project& q) { q = p; }, false);
    }
    canvas_->setMagicMarks(marks(t));
    if (!performer_ && t > workEnd_ && final_.duration() > 0) {
        // Zooms out to fit the finished cut as the cursors head home.
        const double u = inOut((t - workEnd_) / std::max(0.1, showEnd_ - workEnd_ - 0.05));
        EditorModel& m = c_.model();
        const double fit = (m.view().viewWidth - 80) / final_.duration();
        m.setView(startPPS_ + (fit - startPPS_) * u, 0.0);
    }
    if (!performer_) flashViewer(t);
    update();
    if (t >= showEnd_) finish(true);
}

void MagicShow::flashViewer(double t) {
    // Not too often: each is a full-size frame for the viewer. Steps through the shots already on the timeline, in
    // order; the preview keeps the last frame until the next has arrived, so the viewer never goes black.
    if (t >= workEnd_ || t - lastFlash_ < 0.3) return;
    std::vector<const Clip*> shots;
    for (const auto& c : c_.model().project().clips) if (c.kind == ClipKind::video) shots.push_back(&c);
    if (shots.empty()) return;
    std::sort(shots.begin(), shots.end(), [](const Clip* a, const Clip* b) {
        return a->start != b->start ? a->start < b->start : a->trackID.toString() < b->trackID.toString();
    });
    flashIndex_ = (flashIndex_ + 1) % int(shots.size());
    const Clip* c = shots[size_t(flashIndex_)];
    const MediaAsset* a = c_.model().project().asset(c->assetID);
    if (!a) return;
    lastFlash_ = t;
    c_.sourcePreview().show(*a, c->sourceStart + c->duration * 0.6);
    flashed_ = true;
}

void MagicShow::finish(bool finished) {
    if (endedAt_ >= 0) return;
    endedAt_ = wall();
    qApp->removeEventFilter(this);
    EditorModel& m = c_.model();
    if (finished) {
        // Every edit made as it ends up: one undo step.
        Project p = plan_.base;
        for (int i : order_) edit(i).apply(p);
        m.live([&](Project& q) { q = p; }, false);
        m.commitLive();
    } else {
        m.discardLive();
    }
    if (flashed_) c_.sourcePreview().clear();
    if (canvas_) canvas_->setMagicMarks({});
    m.setRebuildSuspended(false);
    // An AI app's cursor waits where it stopped until its next call (AgentPresence); this show's fades at once.
    if (performer_ && !agents_.empty() && parentWidget()) {
        const Agent& a = agents_.front();
        const QPointF end = a.jobs.empty() ? spawn_ : points(a.jobs.back()).second;
        AgentPresence::park(performer_->name, performer_->color, end, parentWidget());
        agents_.clear();
    }
    if (!timer_.isActive()) timer_.start(16);
    auto done = std::move(done_);
    if (done) done(finished);
}

void MagicShow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double t = now();
    const double fade = endedAt_ >= 0 ? std::max(0.0, 1 - (wall() - endedAt_) / 0.35) : 1.0;
    p.setOpacity(fade);
    // The Color panel covers the real Inspector while grade cards are stacked in it.
    const auto [b0, b1] = backdropSpan_;
    const double back = cards_.empty() || t < b0 ? 0 : t < b0 + 0.15 ? (t - b0) / 0.15 : t < b1 ? 1 : std::max(0.0, 1 - (t - b1) / 0.15);
    if (back > 0) {
        const QRectF insp = inspectorRect();
        p.save();
        p.setOpacity(fade * back);
        p.fillRect(insp, Theme::panel());
        p.setFont(Theme::font(13, 600));
        p.setPen(Theme::text());
        p.drawText(QRectF(insp.left() + 16, insp.top() + 15, 120, 17), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("Color"));
        int active = 0;
        for (const auto& [id, c] : cards_) if (t >= c.appear && t < c.vanish) ++active;
        if (active > 0) {
            p.setFont(Theme::font(11, 500));
            p.setPen(Theme::textDim());
            p.drawText(QRectF(insp.right() - 136, insp.top() + 17, 120, 15), Qt::AlignRight | Qt::AlignVCenter,
                       QStringLiteral("%1 clip%2").arg(active).arg(active == 1 ? "" : "s"));
        }
        p.restore();
    }
    for (const auto& [id, c] : cards_) drawCard(p, c, t);
    for (size_t ai = 0; ai < agents_.size(); ++ai) {
        const Frame f = frame(int(ai), t);
        if (!f.shown) continue;
        const Agent& a = agents_[ai];
        if (f.menuAt) drawMenu(p, f, a);
        if (f.ghost) drawCarried(p, f, a);
        p.save();
        p.setOpacity(fade * f.opacity);
        drawCursor(p, f.pos, a.color, f.label, f.scale);
        p.restore();
    }
}

void MagicShow::drawCarried(QPainter& p, const Frame& f, const Agent& a) {
    // The clip being placed, as its picture, growing to its size on the timeline.
    const QRectF ghost = *f.ghost;
    QImage poster;
    if (f.ghostAsset) if (const MediaAsset* m = c_.model().project().asset(*f.ghostAsset)) if (m->kind != MediaKind::audio) poster = c_.thumbnails().poster(*m);
    p.save();
    p.setOpacity(p.opacity() * 0.9);
    QPainterPath round;
    round.addRoundedRect(ghost, 4, 4);
    if (!poster.isNull()) {
        p.setClipPath(round);
        const double sc = std::max(ghost.width() / poster.width(), ghost.height() / poster.height());
        p.drawImage(QRectF(ghost.center().x() - poster.width() * sc / 2, ghost.center().y() - poster.height() * sc / 2, poster.width() * sc, poster.height() * sc), poster);
        p.setClipping(false);
    } else {
        QColor fill = a.color;
        fill.setAlphaF(0.3f);
        p.fillPath(round, fill);
    }
    p.setPen(QPen(a.color, 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawPath(round);
    p.restore();
}

void MagicShow::drawMenu(QPainter& p, const Frame& f, const Agent& a) {
    // The right-click menu a cursor picks a transition from.
    const QPointF at = *f.menuAt + QPointF(4, 6);
    p.save();
    p.setOpacity(p.opacity() * f.menuOpen);
    p.translate(at);
    p.scale(0.85 + 0.15 * f.menuOpen, 0.85 + 0.15 * f.menuOpen);
    p.setPen(QPen(QColor(255, 255, 255, 36), 1));
    p.setBrush(QColor(0x26, 0x26, 0x26));
    p.drawRoundedRect(QRectF(0.5, 0.5, 115, 69), 7, 7);
    static const char* items[] = {"Dissolve", "Dip to Black", "Wipe"};
    if (f.menuPicked) {
        QColor hl = a.color;
        hl.setAlphaF(0.85f);
        p.setPen(Qt::NoPen);
        p.setBrush(hl);
        p.drawRoundedRect(QRectF(4, 4 + 21 * std::clamp(f.menuKind, 0, 2), 108, 20), 4, 4);
    }
    p.setFont(Theme::font(11, 500));
    p.setPen(Theme::text());
    for (int i = 0; i < 3; ++i) p.drawText(QRectF(12, 7 + i * 21, 96, 15), Qt::AlignLeft | Qt::AlignVCenter, QString::fromLatin1(items[i]));
    p.restore();
}

void MagicShow::drawCard(QPainter& p, const Card& c, double t) {
    if (t < c.appear || t >= c.vanish + 0.16) return;
    // Controls follow the cursors dragging them; the look is picked as its click ends.
    double values[3];
    for (int i = 0; i < 3; ++i) values[i] = MagicEdit::gradeValue(c.before, MagicGradeKey(i));
    std::optional<QString> picked;
    bool chipLit = false;
    for (int i : c.jobs) {
        const Slot& s = slots_[size_t(i)];
        const MagicEdit& e = edit(i);
        const double u = t < s.start ? 0 : inOut((t - s.start) / std::max(0.01, s.end - s.start));
        if (e.kind == MagicEdit::Kind::look) {
            if (t >= s.end) picked = e.text;
            chipLit |= t >= s.start && t < s.end + 0.1;
        } else {
            const int k = int(e.key);
            values[k] = t >= s.end ? e.to : values[k] + (e.to - values[k]) * u;
        }
    }
    const QRectF f = cardFrame(c);
    QPointF centre = f.center();
    double scale = 1, alpha = 1;
    if (t < c.appear + 0.16) {
        // Slides into its place in the Inspector.
        const double u = 1 - std::pow(1 - (t - c.appear) / 0.16, 3);
        centre.rx() += 40 * (1 - u);
        alpha = u;
    } else if (t > c.vanish) {
        // Done: shrinks away down onto its clip.
        double u = (t - c.vanish) / 0.16;
        u = u < 0.5 ? 2 * u * u : 1 - std::pow(-2 * u + 2, 2) / 2;
        QPointF clip = centre;
        if (canvas_) if (const Clip* cl = c_.model().project().clip(c.clip)) if (auto r = canvas_->rect(*cl))
            clip = QPointF(canvas_->mapTo(parentWidget(), r->center().toPoint()));
        centre = centre + (clip - centre) * u;
        scale = 1 - 0.7 * u;
        alpha = 1 - u;
    }
    const double w = f.width(), h = f.height();
    p.save();
    p.setOpacity(p.opacity() * alpha);
    p.translate(centre);
    p.scale(scale, scale);
    p.translate(-w / 2, -h / 2);
    p.setPen(QPen(QColor(255, 255, 255, 23), 1));
    p.setBrush(QColor(0x18, 0x18, 0x18));
    p.drawRoundedRect(QRectF(0.5, 0.5, w - 1, h - 1), 8, 8);
    auto text = [&](const QString& s, QRectF r, double size, int weight, const QColor& color, Qt::Alignment align = Qt::AlignLeft) {
        p.setFont(Theme::font(size, weight));
        p.setPen(color);
        p.drawText(r, align | Qt::AlignVCenter, QFontMetrics(p.font()).elidedText(s, Qt::ElideMiddle, int(r.width())));
    };
    text(QStringLiteral("GRADE"), QRectF(10, 8, 44, 12), 9, 700, Theme::textFaint());
    text(c.name, QRectF(52, 7, w - 62, 13), 10.5, 600, Theme::text());
    text(QStringLiteral("Look"), QRectF(10, 27, 56, 13), 10, 500, Theme::textDim());
    // The Look chip: the look picked (lit while it's being picked).
    const QRectF chip(84 - 6, 24, w - 84 - 4, 18);
    p.setPen(QPen(chipLit ? QColor(255, 255, 255, 128) : QColor(255, 255, 255, 20), 1));
    p.setBrush(QColor(0x23, 0x23, 0x23));
    p.drawRoundedRect(chip.adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
    QString look = QStringLiteral("None");
    if (picked) {
        look = BuiltInLook::named(*picked) ? *picked : QFileInfo(*picked).completeBaseName();
    } else if (c.before && c.before->look) {
        look = c.before->lookLabel();
    }
    text(look, chip.adjusted(8, 0, -8, 0), 10, 500, picked ? Theme::text() : Theme::textDim());
    static const char* labels[] = {"Exposure", "Contrast", "Saturation"};
    const double track = w - 84 - 46;
    for (int i = 0; i < 3; ++i) {
        const auto key = MagicGradeKey(i);
        const double y = 54 + i * 15;
        const double v = values[i];
        text(QString::fromLatin1(labels[i]), QRectF(10, y - 7, 70, 13), 10, 500, Theme::textDim());
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(255, 255, 255, 33));
        p.drawRoundedRect(QRectF(84, y - 1, track, 2), 1, 1);
        const double x = 84 + knobFraction(key, v) * track, mid = 84 + knobFraction(key, 0) * track;
        p.setBrush(Theme::text());
        p.drawRoundedRect(QRectF(std::min(x, mid), y - 1, std::abs(x - mid), 2), 1, 1);
        p.setPen(QPen(QColor(0x16, 0x16, 0x16), 2));
        p.drawEllipse(QPointF(x, y), 5.5, 5.5);
        p.setFont(Theme::mono(9.5, 500));
        p.setPen(std::abs(v) > 0.001 ? Theme::text() : Theme::textFaint());
        p.drawText(QRectF(w - 40, y - 7, 30, 13), Qt::AlignRight | Qt::AlignVCenter, knobText(key, v));
    }
    p.restore();
}

void MagicShow::drawCursor(QPainter& p, QPointF o, const QColor& color, const QString& tag, double press) {
    // The arrow in the cursor's colour with a white outline and a soft shadow (MagicShow.cursorImage).
    static const QPointF shape[] = {{0, 0}, {0, 16.5}, {4.2, 12.6}, {7.1, 19}, {9.6, 17.9}, {6.8, 11.6}, {12.4, 11.6}};
    QPainterPath arrow;
    arrow.moveTo(o);
    for (size_t i = 1; i < std::size(shape); ++i) arrow.lineTo(o + shape[i]);
    arrow.closeSubpath();
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(o);
    p.scale(press, press);
    p.translate(-o);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 70));
    p.drawPath(arrow.translated(0, 1.2));
    p.setPen(QPen(Qt::white, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.setBrush(color);
    p.drawPath(arrow);
    p.restore();
    if (tag.isEmpty()) return;
    // Its tag: what it's doing (or its name), white on its colour darkened a little.
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setFont(Theme::font(10, 600));
    const double w = std::ceil(QFontMetricsF(p.font()).horizontalAdvance(tag)) + 12;
    const QRectF r(o.x() + 10, o.y() + 18, w, 16);
    QColor bg = QColor::fromRgbF(color.redF() * 0.82f, color.greenF() * 0.82f, color.blueF() * 0.82f);
    p.setPen(Qt::NoPen);
    p.setBrush(bg);
    p.drawRoundedRect(r, 4, 4);
    p.setPen(bg.lightness() > 170 ? QColor(20, 20, 20) : Qt::white);
    p.drawText(r.adjusted(0, 0, 0, -0.5), Qt::AlignCenter, tag);
    p.restore();
}

} // namespace er
