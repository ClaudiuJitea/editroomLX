#include "MagicPopover.h"
#include "LocalMagic.h"
#include "MagicShow.h"
#include "MentionField.h"
#include "ui/Controller.h"
#include "ui/Symbols.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QScreen>
#include <QScrollArea>
#include <QSettings>
#include <QTextBlock>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidgetAction>

namespace er {

namespace {

QColor chipColor() { return Theme::hex(Theme::p().chip); }

/// An AI's mark (AppLogo, as drawn when the app's own icon isn't to hand): Claude's orange with its asterisk, the
/// others light with a dashed ring. Local is a wand.
void drawLogo(QPainter& p, std::optional<MagicAgent::Kind> k, QRectF r) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    if (!k) {
        Symbols::draw(p, QStringLiteral("wand.and.sparkles"), r.center(), r.height() * 0.85, Theme::text(), 600);
        p.restore();
        return;
    }
    const bool claude = *k == MagicAgent::Kind::claude;
    p.setPen(Qt::NoPen);
    p.setBrush(claude ? QColor(0xD9, 0x77, 0x57) : QColor(0xF2, 0xF2, 0xF0));
    p.drawRoundedRect(r, r.width() * 0.24, r.width() * 0.24);
    const QPointF c = r.center();
    const double s = r.width() * 0.25;
    p.setPen(QPen(claude ? Qt::white : Qt::black, std::max(1.0, r.width() * 0.09), claude ? Qt::SolidLine : Qt::DotLine, Qt::RoundCap));
    if (claude) {
        for (int i = 0; i < 6; ++i) {
            const double a = i * M_PI / 6;
            p.drawLine(c + QPointF(std::cos(a) * s, std::sin(a) * s), c - QPointF(std::cos(a) * s, std::sin(a) * s));
        }
    } else {
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, s, s);
    }
    p.restore();
}

QIcon logoIcon(std::optional<MagicAgent::Kind> k) {
    QPixmap pm(32, 32);
    pm.setDevicePixelRatio(2);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    drawLogo(p, k, QRectF(0, 0, 16, 16).adjusted(1, 1, -1, -1));
    p.end();
    return QIcon(pm);
}

/// A logo on its own (the setup steps' 32 px one, the note's 18 px one).
class Logo : public QWidget {
public:
    Logo(std::optional<MagicAgent::Kind> k, int size) : k_(k) { setFixedSize(size, size); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        drawLogo(p, k_, QRectF(rect()));
    }
private:
    std::optional<MagicAgent::Kind> k_;
};

/// The small rounded chips under the prompt (ChipLabel): a logo or symbol, the title, a chevron.
class Chip : public QAbstractButton {
public:
    Chip(const QString& title, std::function<void(QPainter&, QRectF)> mark, QWidget* parent = nullptr)
        : QAbstractButton(parent), title_(title), mark_(std::move(mark)) {
        setCursor(Qt::PointingHandCursor);
        setFixedHeight(24);
        const int markW = mark_ ? 13 + 5 : 0;
        setFixedWidth(9 + markW + QFontMetrics(Theme::font(11, 500)).horizontalAdvance(title_) + 4 + 8 + 9);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::ink(underMouse() ? 0.12 : 0.07));
        p.drawRoundedRect(QRectF(rect()), 12, 12);
        double x = 9;
        if (mark_) {
            mark_(p, QRectF(x, (height() - 13) / 2.0, 13, 13));
            x += 13 + 5;
        }
        p.setFont(Theme::font(11, 500));
        p.setPen(chipColor());
        const int tw = QFontMetrics(p.font()).horizontalAdvance(title_);
        p.drawText(QRectF(x, 0, tw + 1, height()), Qt::AlignVCenter | Qt::AlignLeft, title_);
        QColor c = chipColor();
        c.setAlphaF(0.7f);
        Symbols::draw(p, QStringLiteral("chevron.down"), QPointF(x + tw + 4 + 4, height() / 2.0), 8, c, 700);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    QString title_;
    std::function<void(QPainter&, QRectF)> mark_;
};

/// The round icon buttons Ideas and History open from (MenuIcon).
class MenuIcon : public QAbstractButton {
public:
    MenuIcon(const QString& symbol, const QString& help, QWidget* parent = nullptr) : QAbstractButton(parent), symbol_(symbol) {
        setFixedSize(24, 24);
        setCursor(Qt::PointingHandCursor);
        setToolTip(help);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hover = underMouse();
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::ink(hover ? 0.12 : 0.07));
        p.drawEllipse(QRectF(rect()));
        Symbols::draw(p, symbol_, QPointF(12, 12), 11, hover ? Theme::text() : chipColor(), 600);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    QString symbol_;
};

/// A History row: the prompt in two lines at most, the AI it went to in a badge on the right, lit under the pointer.
class HistoryRow : public QWidget {
public:
    HistoryRow(const MagicHistoryEntry& e, std::function<void(QString)> pick) : entry_(e), pick_(std::move(pick)) {
        setMouseTracking(true);
        setToolTip(e.text);
        text_ = MagicPopover::wrapped(e.text);
        const auto k = MagicAgent::kind(e.tab);
        badge_ = k ? MagicAgent::name(*k) : e.tab == QLatin1String("local") ? QStringLiteral("Local") : QString();
        const int lines = int(text_.count(u'\n')) + 1;
        setFixedSize(330, QFontMetrics(Theme::font(13)).height() * lines + 8);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse()) {
            p.setPen(Qt::NoPen);
            p.setBrush(Theme::highlight());
            p.drawRoundedRect(QRectF(rect()).adjusted(5, 1, -5, -1), 4, 4);
        }
        QRectF badge;
        if (!badge_.isEmpty()) {
            p.setFont(Theme::font(11, 600));
            const int bw = QFontMetrics(p.font()).horizontalAdvance(badge_) + 14;
            badge = QRectF(width() - 14 - bw, (height() - 18) / 2.0, bw, 18);
            p.setPen(Qt::NoPen);
            p.setBrush(Theme::ink(0.1));
            p.drawRoundedRect(badge, 9, 9);
            p.setPen(Theme::textDim());
            p.drawText(badge, Qt::AlignCenter, badge_);
        }
        p.setFont(Theme::font(13));
        p.setPen(Theme::text());
        const double right = badge.isNull() ? width() - 14 : badge.left() - 8;
        p.drawText(QRectF(14, 4, right - 14, height() - 8), Qt::AlignLeft | Qt::AlignVCenter, text_);
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
    void mouseReleaseEvent(QMouseEvent*) override { pick_(entry_.text); }
private:
    MagicHistoryEntry entry_;
    std::function<void(QString)> pick_;
    QString text_, badge_;
};

QString planName(MagicAgent::Kind k) { return k == MagicAgent::Kind::gemini ? QStringLiteral("Google") : MagicAgent::name(k); }

} // namespace

std::function<void()>& MagicPopover::openMagicSettings() {
    static std::function<void()> f;
    return f;
}

std::vector<std::pair<QString, std::vector<MagicPopover::Idea>>> MagicPopover::ideas(bool local, bool hasEdit) {
    using S = std::vector<Idea>;
    std::vector<std::pair<QString, S>> out;
    if (local) {
        // Only what Local can do (length, pace, a look, music, frame shape, speed, levels), said the short way its
        // reader understands best.
        if (hasEdit) out.push_back({QStringLiteral("Improve"), S{
            {"Tighten it", "scissors", "Make it shorter and faster."},
            {"Cut to the beat", "metronome", "Cut it to the beat of the music."},
            {"One look", "camera.filters", "Give every shot the Film print look."},
            {"Clean it up", "sparkles", "Take out repeats and weak shots, and trim long shots."}}});
        out.push_back({QStringLiteral("Create"), S{
            {"Quick cut", "wand.and.stars", "Make a new quick cut of the best moments, to the beat."},
            {"30-second highlight", "star", "Make a fast 30 second highlight cut to the beat."},
            {"Vertical reel", "iphone", "Make a 20 second vertical video, fast."},
            {"Timelapse", "timer", "Speed every shot up 8x, over the music."},
            {"Slow and calm", "tortoise", "Make a calm 60 second cut."}}});
        out.push_back({QStringLiteral("Sound"), S{{"Even out levels", "slider.horizontal.3", "Make all audio clips the same output level."}}});
        return out;
    }
    if (hasEdit) out.push_back({QStringLiteral("Improve"), S{
        {"Tighten it", "scissors", "Make this shorter so people keep watching: open on the strongest moment, cut the slow starts and ends of shots, and drop weak or repeated shots."},
        {"Cut to the beat", "metronome", "Recut this to the beat of the music: cuts on beats, the biggest moments on bar starts, and end on a bar."},
        {"Smooth it out", "wind", "Smooth this out: fix jumpy cuts, add a dissolve only where the scene changes, even out the sound, and fade in and out."},
        {"One look", "camera.filters", "Give it one consistent look: the same warm film grade on every shot, matched in brightness so it feels like one film."}}});
    out.push_back({QStringLiteral("Create"), S{
        {"Story", "book", "Make the best story you can from this footage: a clear beginning, middle and end, the strongest moments where they land hardest, and shots left to breathe where it matters."},
        {"Highlight reel", "sparkles", "Make a 30 to 60 second highlight reel of the best moments, cut to the beat of the music, opening on the strongest shot and ending on a bar."},
        {"Timelapse", "timer", "Make a timelapse over the music: speed the footage up, cut out the dead space where nothing changes, keep the moments where something happens, and end on the strongest shot."},
        {"Vlog", "person.wave.2", "Make an engaging vlog, up to 8 minutes: hook in the first few seconds, keep the parts where someone is talking or something happens, cut pauses, retakes and repeats, and add short titles to mark each part."},
        {"Vertical reel", "iphone", "Make a fast, punchy 15 to 30 second vertical video for Reels and TikTok: 1080 by 1920, a hook in the first second, quick cuts on the beat."}}});
    out.push_back({QStringLiteral("Sound"), S{
        {"Find music", "magnifyingglass", "Find music that suits this video and add it to the timeline. Make sure the music is royalty free and does not require attribution."},
        {"Music and levels", "music.note", "Pick the best music in my Media for this edit, cut so the music and pictures land together, keep voices clear over it, and fade in and out."}}});
    return out;
}

QString MagicPopover::wrapped(const QString& text, int width) {
    const QStringList words = text.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    QStringList lines{QString()};
    int i = 0;
    while (i < words.size()) {
        const QString& w = words[i];
        QString& line = lines.last();
        if (line.isEmpty() || line.size() + 1 + w.size() <= width) {
            line = line.isEmpty() ? w.left(width) : line + u' ' + w;
            ++i;
        } else if (lines.size() < 2) {
            lines << QString();
        } else {
            break;
        }
    }
    if (i < words.size()) {
        QString last = lines.last();
        if (last.size() > width - 1) last = last.left(width - 1).trimmed();
        lines.last() = last + QStringLiteral("…");
    }
    return lines.join(u'\n');
}

std::optional<QString> MagicPopover::recalled(const std::vector<MagicHistoryEntry>& history, const QString& now, bool back) {
    if (history.empty()) return std::nullopt;
    const QString t = now.trimmed();
    if (t.isEmpty()) {
        if (!back) return std::nullopt;
        return history.front().text;
    }
    int at = -1;
    for (size_t i = 0; i < history.size(); ++i) if (history[i].text == t) { at = int(i); break; }
    if (at < 0) return std::nullopt;
    if (back) return at + 1 < int(history.size()) ? history[size_t(at) + 1].text : history[size_t(at)].text;
    return at > 0 ? history[size_t(at) - 1].text : QString();
}

MagicPopover::MagicPopover(Controller& c, MagicAgent& agent, QWidget* parent) : QFrame(parent, Qt::Popup), c_(c), agent_(agent) {
    setObjectName(QStringLiteral("magicPopover"));
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral("#magicPopover { background: %1; border: 1px solid %2; border-radius: 10px; }")
                      .arg(Theme::panel().name(), Theme::stroke().name(QColor::HexArgb)));
    setFixedWidth(380);
    root_ = new QVBoxLayout(this);
    root_->setContentsMargins(14, 14, 14, 14);
    root_->setSpacing(0);
    // The tab saved isn't shown any more: the first that is.
    const QStringList shown = MagicAgent::shownTabs();
    if (!shown.contains(QSettings().value(QStringLiteral("magicTab")).toString())) QSettings().setValue(QStringLiteral("magicTab"), shown.front());
    build();
}

QString MagicPopover::tab() const {
    const QStringList shown = MagicAgent::shownTabs();
    const QString saved = QSettings().value(QStringLiteral("magicTab")).toString();
    return shown.contains(saved) ? saved : shown.front();
}

void MagicPopover::popUp(QWidget* anchor) {
    adjustSize();
    QPoint at = anchor ? anchor->mapToGlobal(QPoint(anchor->width() / 2 - width() / 2, anchor->height() + 6)) : pos();
    if (anchor) if (QScreen* s = anchor->screen()) {
        const QRect g = s->availableGeometry();
        at.setX(std::clamp(at.x(), g.left() + 4, std::max(g.left() + 4, g.right() - width() - 4)));
    }
    move(at);
    show();
    if (box_) box_->setFocus();
}

QWidget* MagicPopover::planNote(const QString& text) {
    auto* l = new QLabel(text);
    l->setFont(Theme::font(10.5));
    l->setStyleSheet(QStringLiteral("color: %1; padding-left: 4px;").arg(Theme::textFaint().name()));
    return l;
}

QWidget* MagicPopover::aiChip() {
    const auto k = MagicAgent::kind(tab());
    const bool ready = k && !MagicAgent::cli(*k).isEmpty() && agent_.connected(*k);
    QString title = QStringLiteral("Local");
    if (k) {
        title = MagicAgent::name(*k);
        if (ready) for (const auto& o : agent_.models(*k)) if (o.id == agent_.model(*k)) title = o.name;
    }
    auto* chip = new Chip(title, [k](QPainter& p, QRectF r) { drawLogo(p, k, r); });
    chip->setObjectName(QStringLiteral("magicAIChip"));
    chip->setToolTip(QStringLiteral("Which AI and model makes the edit"));
    connect(chip, &QAbstractButton::clicked, this, [this, chip] {
        QMenu menu(chip);
        const QStringList shown = MagicAgent::shownTabs();
        const QString current = tab();
        auto pickTab = [this](const QString& raw) {
            QSettings().setValue(QStringLiteral("magicTab"), raw);
            QMetaObject::invokeMethod(this, [this] { build(); }, Qt::QueuedConnection);
        };
        auto models = [this, current, pickTab](QMenu* into, const QString& raw, MagicAgent::Kind kk) {
            for (const auto& o : agent_.models(kk)) {
                QAction* a = into->addAction(o.name);
                a->setCheckable(true);
                a->setChecked(raw == current && o.id == agent_.model(kk));
                const QString id = o.id, eff = o.defaultEffort;
                const QStringList efforts = o.efforts;
                connect(a, &QAction::triggered, this, [this, raw, kk, id, eff, efforts, pickTab] {
                    // Keep the effort if the new model has it.
                    const QString e = agent_.effort(kk);
                    agent_.setModel(kk, id, efforts.contains(e) ? e : eff);
                    pickTab(raw);
                });
            }
        };
        auto available = [this](MagicAgent::Kind kk) { return !MagicAgent::cli(kk).isEmpty() && agent_.connected(kk); };
        // Just one AI, set up: its models at once, with no AI to pick first.
        if (shown.size() == 1 && MagicAgent::kind(shown.front()) && available(*MagicAgent::kind(shown.front()))) {
            models(&menu, shown.front(), *MagicAgent::kind(shown.front()));
        } else {
            for (const QString& raw : shown) {
                const auto kk = MagicAgent::kind(raw);
                if (!kk) {
                    QAction* l = menu.addAction(logoIcon(std::nullopt), QStringLiteral("Local"));
                    l->setCheckable(true);
                    l->setChecked(current == raw);
                    connect(l, &QAction::triggered, this, [pickTab] { pickTab(QStringLiteral("local")); });
                    continue;
                }
                if (available(*kk)) {
                    QMenu* sub = menu.addMenu(logoIcon(kk), MagicAgent::name(*kk));
                    models(sub, raw, *kk);
                } else {
                    QAction* a = menu.addAction(logoIcon(kk), MagicAgent::name(*kk));
                    a->setCheckable(true);
                    a->setChecked(current == raw);
                    connect(a, &QAction::triggered, this, [pickTab, raw] { pickTab(raw); });
                }
            }
            if (shown == QStringList{QStringLiteral("local")}) {
                menu.addSeparator();
                menu.addAction(QStringLiteral("Add Model…"), this, [this] { close(); if (openMagicSettings()) openMagicSettings()(); });
            }
        }
        menu.exec(chip->mapToGlobal(QPoint(0, chip->height() + 2)));
    });
    return chip;
}

QWidget* MagicPopover::effortChip(MagicAgent::Kind k) {
    auto* chip = new Chip(MagicAgent::effortName(agent_.effort(k)), [](QPainter& p, QRectF r) {
        Symbols::draw(p, QStringLiteral("gauge.with.dots.needle.33percent"), r.center(), 10, chipColor(), 600);
    });
    chip->setObjectName(QStringLiteral("magicEffortChip"));
    chip->setToolTip(QStringLiteral("How hard %1 thinks: higher is slower and uses more of your plan").arg(MagicAgent::name(k)));
    connect(chip, &QAbstractButton::clicked, this, [this, chip, k] {
        QMenu menu(chip);
        const QString m = agent_.model(k), cur = agent_.effort(k);
        for (const auto& o : agent_.models(k)) {
            if (o.id != m) continue;
            for (const QString& e : o.efforts) {
                QAction* a = menu.addAction(MagicAgent::effortName(e));
                a->setCheckable(true);
                a->setChecked(e == cur);
                connect(a, &QAction::triggered, this, [this, k, m, e] {
                    agent_.setModel(k, m, e);
                    QMetaObject::invokeMethod(this, [this] { build(); }, Qt::QueuedConnection);
                });
            }
        }
        menu.exec(chip->mapToGlobal(QPoint(0, chip->height() + 2)));
    });
    return chip;
}

QWidget* MagicPopover::centered(MagicAgent::Kind k, const QString& title, const QString& text, QWidget* buttons, const QString& failure) {
    // A step to set an AI up, the prompt's height so the panel doesn't change size: logo, title and a line or two in
    // the middle, then the AI chip and the step's buttons where the prompt's are.
    auto* w = new QWidget;
    w->setObjectName(QStringLiteral("magicSetup"));
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto* middle = new QVBoxLayout;
    middle->setContentsMargins(10, 0, 10, 0);
    middle->setSpacing(0);
    middle->addStretch();
    auto* logo = new Logo(k, 32);
    middle->addWidget(logo, 0, Qt::AlignHCenter);
    middle->addSpacing(7);
    auto* t = new QLabel(title);
    t->setObjectName(QStringLiteral("magicSetupTitle"));
    t->setFont(Theme::font(13, 600));
    t->setAlignment(Qt::AlignHCenter);
    middle->addWidget(t);
    middle->addSpacing(3);
    auto* body = new QLabel(text);
    body->setFont(Theme::font(11.5));
    body->setWordWrap(true);
    body->setAlignment(Qt::AlignHCenter);
    body->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::textDim().name()));
    middle->addWidget(body);
    middle->addStretch();
    v->addLayout(middle, 1);
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(5);
    auto* chipCol = new QVBoxLayout;
    chipCol->setSpacing(5);
    chipCol->addWidget(aiChip(), 0, Qt::AlignLeft);
    chipCol->addWidget(planNote(QStringLiteral("Uses your %1 plan").arg(planName(k))));
    bottom->addLayout(chipCol);
    bottom->addStretch();
    bottom->addWidget(buttons, 0, Qt::AlignVCenter);
    v->addSpacing(11);
    v->addLayout(bottom);
    w->setFixedHeight(151);
    if (failure.isEmpty()) return w;
    auto* outer = new QWidget;
    auto* ov = new QVBoxLayout(outer);
    ov->setContentsMargins(0, 0, 0, 0);
    ov->setSpacing(6);
    ov->addWidget(w);
    auto* why = new QLabel(failure);
    why->setObjectName(QStringLiteral("magicConnectFailure"));
    why->setWordWrap(true);
    why->setAlignment(Qt::AlignHCenter);
    why->setFont(Theme::font(11));
    why->setStyleSheet(QStringLiteral("color: #E5735C;"));
    ov->addWidget(why);
    return outer;
}

QWidget* MagicPopover::promptForm(std::optional<MagicAgent::Kind> k) {
    const bool hasEdit = std::any_of(c_.model().project().clips.begin(), c_.model().project().clips.end(),
                                     [](const Clip& c) { return c.kind != ClipKind::audio; });
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    auto* top = new QHBoxLayout;
    auto* heading = new QLabel(hasEdit ? QStringLiteral("What should change?") : QStringLiteral("What should it make?"));
    heading->setObjectName(QStringLiteral("magicHeading"));
    heading->setFont(Theme::font(13, 600));
    top->addWidget(heading);
    top->addStretch();
    // Ideas fill the box, to send as they are or change first.
    auto* ideasButton = new MenuIcon(QStringLiteral("lightbulb"), QStringLiteral("Ideas"));
    ideasButton->setObjectName(QStringLiteral("magicIdeas"));
    connect(ideasButton, &QAbstractButton::clicked, this, [this, ideasButton] { openIdeas(ideasButton); });
    auto* historyButton = new MenuIcon(QStringLiteral("clock.arrow.circlepath"), QStringLiteral("History"));
    historyButton->setObjectName(QStringLiteral("magicHistory"));
    connect(historyButton, &QAbstractButton::clicked, this, [this, historyButton] { openHistory(historyButton); });
    top->addWidget(ideasButton);
    top->addSpacing(5);
    top->addWidget(historyButton);
    v->addLayout(top);
    v->addSpacing(8);
    // The box: as tall as its text, three lines at least, up to three times that; past that it scrolls.
    box_ = new MentionField(c_.model());
    box_->setObjectName(QStringLiteral("magicBox"));
    box_->setFont(Theme::font(12.5));
    box_->setStyleSheet(QStringLiteral("QPlainTextEdit { background: %1; border: 1px solid %2; border-radius: 8px; padding: 5px 9px; }")
                            .arg(Theme::field().name(QColor::HexArgb), Theme::stroke().name(QColor::HexArgb)));
    const QString name = k ? MagicAgent::name(*k) : QString();
    box_->setPlaceholderText(!k ? (hasEdit ? QStringLiteral("Describe what to change (length, pace, look, music, vertical), or leave this empty to improve the edit.")
                                           : QStringLiteral("Describe the video you want (length, pace, look, music, vertical), or leave this empty for the best cut."))
                                : (hasEdit ? QStringLiteral("Describe what to change, or leave this empty and %1 will make the best video it can from your Media.").arg(name)
                                           : QStringLiteral("Describe the video you want, or leave this empty and %1 will make the best video it can from the clips and music in your Media.").arg(name)));
    // Clips selected: the prompt starts pointing at them (easy to delete for a whole-edit ask). A leftover "@selected"
    // alone, with nothing selected now, goes.
    const QString kept = agent_.prompt.trimmed();
    if (kept.isEmpty() || kept == QLatin1String("@selected")) {
        const auto& sel = c_.model().selection();
        const bool picked = std::any_of(c_.model().project().clips.begin(), c_.model().project().clips.end(), [&](const Clip& c) { return sel.count(c.id) > 0; });
        agent_.prompt = picked ? QStringLiteral("@selected ") : QString();
    }
    box_->setPlainText(agent_.prompt);
    box_->moveCursor(QTextCursor::End);
    auto fit = [this] {
        const double lines = std::max(1.0, box_->document()->documentLayout()->documentSize().height());
        const double text = lines * QFontMetrics(box_->font()).lineSpacing() + 9 * 2 + 4;
        const QString shown = box_->toPlainText().isEmpty() ? box_->placeholderText() : QString();
        double want = text;
        if (!shown.isEmpty()) {
            // The placeholder wraps too.
            const QRect r = QFontMetrics(box_->font()).boundingRect(QRect(0, 0, 380 - 28 - 28, 1000), Qt::TextWordWrap, shown);
            want = r.height() + 9 * 2 + 4;
        }
        box_->setFixedHeight(int(std::clamp(want, 66.0, 66.0 * 3)));
    };
    connect(box_, &QPlainTextEdit::textChanged, this, [this, fit] { agent_.prompt = box_->toPlainText(); fit(); });
    QMetaObject::invokeMethod(this, fit, Qt::QueuedConnection);
    box_->setFixedHeight(66);
    box_->recall = [this](bool back) {
        const auto t = recalled(c_.model().magicHistory(), box_->toPlainText(), back);
        if (!t) return false;
        box_->setPlainText(*t);
        return true;
    };
    connect(box_, &MentionField::submitted, this, &MagicPopover::go);
    v->addWidget(box_);
    v->addSpacing(11);
    auto* bottom = new QHBoxLayout;
    bottom->setSpacing(5);
    auto* chipCol = new QVBoxLayout;
    chipCol->setSpacing(5);
    auto* chips = new QHBoxLayout;
    chips->setSpacing(5);
    chips->addWidget(aiChip());
    if (k && !agent_.effort(*k).isEmpty()) chips->addWidget(effortChip(*k));
    chips->addStretch();
    chipCol->addLayout(chips);
    // The model, and whose plan it uses, under it; Local runs on this computer.
    chipCol->addWidget(planNote(k ? QStringLiteral("Uses your %1 plan").arg(MagicAgent::name(*k)) : QStringLiteral("On this computer")));
    bottom->addLayout(chipCol, 1);
    auto* make = new PillButton(QStringLiteral("Make it"), true);
    make->setObjectName(QStringLiteral("magicMake"));
    connect(make, &QPushButton::clicked, this, &MagicPopover::go);
    bottom->addWidget(make, 0, Qt::AlignVCenter);
    v->addLayout(bottom);
    return w;
}

void MagicPopover::build() {
    box_ = nullptr;
    if (content_) {
        root_->removeWidget(content_);
        content_->deleteLater();
    }
    const QString t = tab();
    const auto k = MagicAgent::kind(t);
    if (!k) {
        content_ = promptForm(std::nullopt);
    } else if (MagicAgent::cli(*k).isEmpty()) {
        // Not on this computer: what it goes through, and where to get it.
        QString title, text, button, url;
        switch (*k) {
        case MagicAgent::Kind::claude:
            title = QStringLiteral("Get Claude Code");
            text = QStringLiteral("Claude edits for you through Claude Code on this computer. Install it, then come back to connect.");
            button = QStringLiteral("Download Claude Code");
            url = QStringLiteral("https://claude.com/claude-code");
            break;
        case MagicAgent::Kind::chatgpt:
            title = QStringLiteral("Get Codex");
            text = QStringLiteral("ChatGPT edits for you through Codex on this computer. Install it, then come back to connect.");
            button = QStringLiteral("Download Codex");
            url = QStringLiteral("https://developers.openai.com/codex/cli");
            break;
        case MagicAgent::Kind::gemini:
            // Magic runs Antigravity's CLI, a separate install from Google.
            title = button = QStringLiteral("Get the Antigravity CLI");
            text = QStringLiteral("Magic runs Gemini with Antigravity's command-line agent and your Antigravity sign-in. Install it once, then come back.");
            url = QStringLiteral("https://antigravity.google/product/antigravity-cli");
            break;
        }
        auto* get = new PillButton(button, true);
        get->setObjectName(QStringLiteral("magicSetupButton"));
        connect(get, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
        content_ = centered(*k, title, text, get);
    } else if (!agent_.connected(*k)) {
        const QString text = *k == MagicAgent::Kind::claude ? QStringLiteral("Let Claude edit for you, with your Claude plan. Nothing is shared until you ask it to make an edit.")
                           : *k == MagicAgent::Kind::gemini ? QStringLiteral("Let Gemini edit for you, with your Google plan. It works through Antigravity on this computer.")
                                                            : QStringLiteral("Let ChatGPT edit for you, with your ChatGPT plan. Nothing is shared until you ask it to make an edit.");
        auto* connectButton = new PillButton(QStringLiteral("Connect"), true);
        connectButton->setObjectName(QStringLiteral("magicSetupButton"));
        const auto kk = *k;
        connect(connectButton, &QPushButton::clicked, this, [this, kk] {
            QApplication::setOverrideCursor(Qt::WaitCursor);
            QString why;
            const bool ok = agent_.connectApp(kk, &why);
            QApplication::restoreOverrideCursor();
            connectFailure_ = ok ? QString() : (why.isEmpty() ? QStringLiteral("Couldn't connect %1.").arg(MagicAgent::name(kk)) : why.left(300));
            QMetaObject::invokeMethod(this, [this] { build(); }, Qt::QueuedConnection);
        });
        content_ = centered(*k, QStringLiteral("Connect %1").arg(MagicAgent::name(*k)), text, connectButton, connectFailure_);
    } else {
        content_ = promptForm(k);
    }
    root_->addWidget(content_);
    adjustSize();
    if (box_ && isVisible()) box_->setFocus();
}

void MagicPopover::openIdeas(QWidget* from) {
    const bool hasEdit = std::any_of(c_.model().project().clips.begin(), c_.model().project().clips.end(),
                                     [](const Clip& c) { return c.kind != ClipKind::audio; });
    QMenu menu(from);
    menu.setObjectName(QStringLiteral("magicIdeasMenu"));
    bool first = true;
    for (const auto& [title, list] : ideas(!MagicAgent::kind(tab()).has_value(), hasEdit)) {
        if (!first) menu.addSeparator();
        first = false;
        menu.addSection(title);
        for (const Idea& idea : list) {
            const QString prompt = idea.prompt;
            menu.addAction(Symbols::icon(idea.symbol, 13, Theme::text()), idea.name, this, [this, prompt] {
                if (box_) { box_->setPlainText(prompt); box_->moveCursor(QTextCursor::End); box_->setFocus(); }
            });
        }
    }
    // Its top under the button, over the box (as History's).
    menu.exec(from->mapToGlobal(QPoint(0, from->height() + 8)));
}

void MagicPopover::openHistory(QWidget* from) {
    QMenu menu(from);
    menu.setObjectName(QStringLiteral("magicHistoryMenu"));
    menu.addSection(QStringLiteral("History"));
    const auto& entries = c_.model().magicHistory();
    if (entries.empty()) {
        menu.addAction(QStringLiteral("Prompts you send show up here."))->setEnabled(false);
    } else {
        // In a list of its own that scrolls past the latest few.
        auto* list = new QWidget;
        auto* lv = new QVBoxLayout(list);
        lv->setContentsMargins(0, 0, 0, 0);
        lv->setSpacing(0);
        int visible = 0, shown = 0;
        for (const auto& e : entries) {
            auto* row = new HistoryRow(e, [this, &menu](const QString& text) {
                menu.close();
                if (box_) { box_->setPlainText(text); box_->moveCursor(QTextCursor::End); box_->setFocus(); }
            });
            lv->addWidget(row);
            if (shown++ < 8) visible += row->height();
        }
        auto* scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidget(list);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setVerticalScrollBarPolicy(entries.size() > 8 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        scroll->setFixedSize(330, visible);
        scroll->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
        auto* action = new QWidgetAction(&menu);
        action->setDefaultWidget(scroll);
        menu.addAction(action);
    }
    menu.exec(from->mapToGlobal(QPoint(0, from->height() + 8)));
}

void MagicPopover::go() {
    const QString t = tab();
    const auto k = MagicAgent::kind(t);
    if (k && (MagicAgent::cli(*k).isEmpty() || !agent_.connected(*k))) return;
    const QString request = box_ ? box_->toPlainText() : agent_.prompt;
    agent_.prompt.clear();
    close();
    if (!k) {
        LocalMagic& local = LocalMagic::of(c_);
        if (local.busy()) return;
        const QString text = request.trimmed();
        c_.model().addMagicPrompt(text, t);
        local.run(text);
        return;
    }
    if (agent_.running()) return;
    c_.model().addMagicPrompt(request, t);
    agent_.start(request, *k);
}

// MARK: - The note

MagicNote::MagicNote(Controller& c, std::optional<MagicAgent::Kind> agent, const QString& text, bool changed, const QString& detail, QWidget* parent)
    : QFrame(parent, Qt::Popup), c_(c) {
    setObjectName(QStringLiteral("magicNote"));
    setAttribute(Qt::WA_StyledBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    setStyleSheet(QStringLiteral("#magicNote { background: %1; border: 1px solid %2; border-radius: 10px; }")
                      .arg(Theme::panel().name(), Theme::stroke().name(QColor::HexArgb)));
    setFixedWidth(340);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(14, 14, 14, 14);
    v->setSpacing(10);
    auto* who = new QHBoxLayout;
    who->setSpacing(7);
    who->addWidget(new Logo(agent, 18));
    auto* name = new QLabel(agent ? MagicAgent::name(*agent) : QStringLiteral("Local"));
    name->setFont(Theme::font(12, 600));
    who->addWidget(name);
    if (!detail.isEmpty()) {
        auto* d = new QLabel(detail);
        d->setObjectName(QStringLiteral("magicNoteDetail"));
        d->setFont(Theme::font(11));
        d->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::textFaint().name()));
        who->addWidget(d);
    }
    who->addStretch();
    v->addLayout(who);
    // AIs write links in Markdown ([CC0](https://…)): shown as links that can be clicked.
    auto* said = new QLabel;
    said->setObjectName(QStringLiteral("magicNoteText"));
    said->setTextFormat(Qt::MarkdownText);
    said->setText(text.isEmpty() ? QStringLiteral("Done.") : text);
    said->setWordWrap(true);
    said->setOpenExternalLinks(true);
    said->setTextInteractionFlags(Qt::TextBrowserInteraction);
    said->setFont(Theme::font(12.5));
    said->setStyleSheet(QStringLiteral("QLabel { color: %1; } a { color: #8AB4FF; }").arg(Theme::text().name()));
    v->addWidget(said);
    auto* buttons = new QHBoxLayout;
    if (changed) {
        auto* undo = new PillButton(QStringLiteral("Undo"));
        undo->setObjectName(QStringLiteral("magicNoteUndo"));
        connect(undo, &QPushButton::clicked, this, [this] {
            close();
            c_.model().undo();
        });
        buttons->addWidget(undo);
    }
    buttons->addStretch();
    auto* done = new PillButton(QStringLiteral("Done"), true);
    done->setObjectName(QStringLiteral("magicNoteDone"));
    done->setDefault(true);
    connect(done, &QPushButton::clicked, this, &QWidget::close);
    buttons->addWidget(done);
    v->addLayout(buttons);
}

void MagicNote::popUp(QWidget* anchor) {
    adjustSize();
    QPoint at = anchor ? anchor->mapToGlobal(QPoint(anchor->width() / 2 - width() / 2, anchor->height() + 6)) : pos();
    if (anchor) if (QScreen* s = anchor->screen()) {
        const QRect g = s->availableGeometry();
        at.setX(std::clamp(at.x(), g.left() + 4, std::max(g.left() + 4, g.right() - width() - 4)));
    }
    move(at);
    show();
    setFocus();
}

void MagicNote::keyPressEvent(QKeyEvent* e) {
    // Space plays and pauses, as it does in the edit, so the result can be watched straight away (the note stays up,
    // Undo with it); Return and Esc close it, as Done does.
    if (e->key() == Qt::Key_Space && e->modifiers() == Qt::NoModifier) { c_.model().togglePlay(); return; }
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter || e->key() == Qt::Key_Escape) { close(); return; }
    QFrame::keyPressEvent(e);
}

} // namespace er
