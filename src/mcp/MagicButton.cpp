#include "MagicButton.h"
#include "LocalMagic.h"
#include "MagicPopover.h"
#include "MagicShow.h"
#include "MagicThinking.h"
#include "ui/Alert.h"
#include "ui/Controller.h"
#include "ui/Symbols.h"
#include "ui/Theme.h"
#include <QApplication>
#include <QLabel>
#include <QPainter>

namespace er {

namespace {
/// What a stopped run says: nothing to show for it (the Mac shows no note when Magic is stopped).
bool stoppedNote(const QString& said, bool changed) { return !changed && said == QLatin1String("Stopped. Nothing was changed."); }
QString sentence(const QString& s) { return s.isEmpty() ? s : s.left(1).toUpper() + s.mid(1); }
QString clipped(const QString& s) { return s.size() > 40 ? s.left(39) + QStringLiteral("…") : s; }
} // namespace

MagicButton::MagicButton(MagicAgent& agent, QWidget* parent) : QAbstractButton(parent), agent_(agent) {
    setObjectName(QStringLiteral("magicButton"));
    setCursor(Qt::PointingHandCursor);
    setFixedHeight(26);
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("magicStatus"));
    status_->setFont(Theme::font(11.5));
    QColor c = Theme::text();
    c.setAlphaF(0.6f);
    status_->setStyleSheet(QStringLiteral("color: %1;").arg(c.name(QColor::HexArgb)));
    status_->setAttribute(Qt::WA_TransparentForMouseEvents);
    tick_.setInterval(80);
    connect(&tick_, &QTimer::timeout, this, [this] {
        spin_ += 30;
        refresh();
    });
    tick_.start();
    connect(this, &QAbstractButton::clicked, this, [this] {
        if (working()) {
            MagicShow::stopAll();
            agent_.stop();
            if (c_) LocalMagic::of(*c_).stop();
            if (auto* t = MagicThinking::current()) t->cancel();
            refresh();
            return;
        }
        emit openRequested();
    });
    connect(&agent_, &MagicAgent::statusChanged, this, &MagicButton::refresh);
    // Said as a run starts, before its program is running: looked at again once it is.
    connect(&agent_, &MagicAgent::statusChanged, this, &MagicButton::refresh, Qt::QueuedConnection);
    connect(&agent_, &MagicAgent::finished, this, [this](const QString& said, bool changed, const QString& failure) {
        const MagicAgent::Kind k = agent_.kind();
        refresh();
        if (!failure.isEmpty()) {
            Alert::run(window(), QStringLiteral("%1 couldn't make the edit").arg(MagicAgent::name(k)), failure, {QStringLiteral("OK")});
            return;
        }
        // Signing in turned down, or stopped: nothing to say.
        if ((said.isEmpty() && !changed) || stoppedNote(said, changed)) return;
        showNote(k, said, changed, agent_.detail());
    });
    setFixedWidth(sizeHint().width());
    refresh();
}

void MagicButton::setController(Controller& c) {
    if (c_ == &c) return;
    for (const auto& l : links_) disconnect(l);
    links_.clear();
    c_ = &c;
    LocalMagic& local = LocalMagic::of(c);
    links_ << connect(&local, &LocalMagic::statusChanged, this, [this, &local] {
        if (local.busy() && !localStarted_.isValid()) localStarted_.start();
        refresh();
    });
    links_ << connect(&local, &LocalMagic::finished, this, [this](const QString& said, bool changed) {
        const int seconds = localStarted_.isValid() ? int(std::round(localStarted_.elapsed() / 1000.0)) : 0;
        localStarted_.invalidate();
        refresh();
        if (stoppedNote(said, changed)) return;
        showNote(std::nullopt, said, changed, QStringLiteral("On this computer · %1s").arg(seconds));
    });
    links_ << connect(&c.model(), &EditorModel::changed, this, &MagicButton::refresh);
    refresh();
}

bool MagicButton::hasMedia() const {
    if (!c_) return false;
    const Project& p = c_->model().project();
    return !p.clips.empty() || std::any_of(p.assets.begin(), p.assets.end(), [](const MediaAsset& a) { return a.kind != MediaKind::audio; });
}

bool MagicButton::working() const {
    return agent_.running() || (c_ && LocalMagic::of(*c_).busy()) || MagicThinking::current() || MagicShow::running();
}

QString MagicButton::worker() const {
    if (agent_.running()) return MagicAgent::name(agent_.kind());
    if ((c_ && LocalMagic::of(*c_).busy()) || MagicThinking::current() || MagicShow::running()) return QStringLiteral("Local");
    return {};
}

QString MagicButton::status() const {
    if (agent_.running()) {
        const QString name = MagicAgent::name(agent_.kind());
        // What it's doing right now, while the thinking show runs; the swarm says "Editing".
        if (MagicThinking::current() && !MagicShow::running() && !agent_.activity().isEmpty()) return sentence(agent_.activity());
        QString s = agent_.status();
        if (s.startsWith(name + QStringLiteral(" is "))) s = s.mid(name.size() + 4);
        if (!s.isEmpty()) return sentence(s);
        if (MagicShow::running()) return QStringLiteral("Editing");
        if (auto* t = MagicThinking::current()) return MagicThinking::word(t->stage());
        return {};
    }
    if (c_) if (const QString s = LocalMagic::of(*c_).status(); !s.isEmpty()) return s;
    if (MagicShow::running()) return QStringLiteral("Editing");
    if (auto* t = MagicThinking::current()) return MagicThinking::word(t->stage());
    return {};
}

QSize MagicButton::sizeHint() const {
    // Sized for who's working (or Magic), with room for Stop: it changes size only when a run starts or ends.
    const QFontMetrics fm(Theme::font(11.5, 600));
    const QString who = worker().isEmpty() ? QStringLiteral("Magic") : worker();
    const int text = std::max(fm.horizontalAdvance(who), fm.horizontalAdvance(QStringLiteral("Stop")));
    return {11 + 12 + 5 + text + 11, 26};
}

void MagicButton::refresh() {
    const bool busy = working();
    if (!busy) spin_ = 0;
    const int w = sizeHint().width();
    if (width() != w) setFixedWidth(w);
    // Not started without media (or while a show runs); Stop always works.
    setEnabled(busy || (hasMedia() && !MagicShow::running()));
    setToolTip(busy ? QStringLiteral("Stop Magic (esc)") : !hasMedia() ? QStringLiteral("Import some clips first")
                                                         : QStringLiteral("Magic: have Claude or ChatGPT edit, or make a quick cut"));
    const QString s = clipped(status());
    if (status_->text() != s) status_->setText(s);
    status_->setVisible(!s.isEmpty());
    // Quick while the spinner turns; otherwise only often enough to notice a show starting.
    tick_.setInterval(busy ? 80 : 400);
    if (busy || busy != wasBusy_) update();
    wasBusy_ = busy;
}

void MagicButton::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const bool busy = working();
    const bool hover = underMouse();
    if (!hasMedia() && !busy) p.setOpacity(0.4);
    p.setPen(QPen(Theme::ink(0.05), 1));
    p.setBrush(Theme::ink(hover && isEnabled() ? 0.14 : 0.08));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), height() / 2.0, height() / 2.0);
    const QFont f = Theme::font(11.5, 600);
    const QString who = worker();
    const bool offerStop = busy && hover;
    const QString text = offerStop ? QStringLiteral("Stop") : who.isEmpty() ? QStringLiteral("Magic") : who;
    const int tw = QFontMetrics(f).horizontalAdvance(text);
    const double total = 12 + 5 + tw;
    double x = (width() - total) / 2;
    const QPointF icon(x + 6, height() / 2.0);
    if (offerStop) {
        Symbols::draw(p, QStringLiteral("stop.fill"), icon, 9, Theme::accent(), 600);
    } else if (!who.isEmpty()) {
        // The spinner: a ring with a gap, turning.
        p.save();
        p.translate(icon);
        p.rotate(spin_);
        QPen ring(Theme::text(), 1.6, Qt::SolidLine, Qt::RoundCap);
        p.setPen(ring);
        p.setBrush(Qt::NoBrush);
        p.drawArc(QRectF(-5, -5, 10, 10), 0, 270 * 16);
        p.restore();
    } else {
        Symbols::draw(p, QStringLiteral("wand.and.sparkles"), icon, 11, Theme::text(), 600);
    }
    p.setFont(f);
    p.setPen(Theme::text());
    p.drawText(QRectF(x + 12 + 5, 0, tw + 2, height()), Qt::AlignVCenter | Qt::AlignLeft, text);
}

void MagicButton::showNote(std::optional<MagicAgent::Kind> who, const QString& said, bool changed, const QString& detail) {
    if (!c_ || !isVisible()) return;
    auto* note = new MagicNote(*c_, who, said, changed, detail, window());
    note->popUp(this);
}

} // namespace er
