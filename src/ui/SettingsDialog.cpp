#include "SettingsDialog.h"
#include "engine/FCPXMLExporter.h"
#include "Updates.h"
#include "Alert.h"
#include "LibraryPanel.h"
#include "Symbols.h"
#include "Theme.h"
#include "Widgets.h"
#include "editor/EditorModel.h"
#include "model/Timecode.h"
#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QDesktopServices>
#include <QLocale>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QScrollArea>
#include <QSettings>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>


namespace {
/// The AIs offered in Magic (MagicAgent.shownTabs, the same setting): until chosen, the apps here and Local.
QStringList magicShown() {
    static const QStringList order{"claude", "chatgpt", "gemini", "local"};
    const QStringList saved = QSettings().value(QStringLiteral("magicTabsShown")).toStringList();
    QStringList out;
    for (const QString& t : order) if (saved.contains(t)) out << t;
    if (!out.isEmpty()) return out;
    for (const QString& t : order) {
        if (t == QLatin1String("local")) { out << t; continue; }
        for (const auto& app : er::SettingsDialog::agentApps()) if (app.raw == t && app.installed && app.installed()) out << t;
    }
    return out;
}
void setMagicShown(const QStringList& tabs) {
    if (tabs.isEmpty()) return;
    QSettings().setValue(QStringLiteral("magicTabsShown"), tabs);
    if (!tabs.contains(QSettings().value(QStringLiteral("magicTab")).toString())) QSettings().setValue(QStringLiteral("magicTab"), tabs.front());
}
} // namespace

namespace er {

std::vector<AgentApp>& SettingsDialog::agentApps() { static std::vector<AgentApp> a; return a; }
AgentServerHooks& SettingsDialog::server() { static AgentServerHooks h; return h; }

namespace {

QColor alpha(QColor c, double a) { c.setAlphaF(float(c.alphaF() * a)); return c; }

class Painted : public QAbstractButton {
public:
    using Paint = std::function<void(QPainter&, const QRectF&, bool hovering)>;
    Painted(QSize size, Paint paint, QWidget* parent = nullptr) : QAbstractButton(parent), paint_(std::move(paint)) { setFixedSize(size); }
    void setPaint(Paint p) { paint_ = std::move(p); update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        paint_(p, QRectF(rect()), underMouse());
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
    Paint paint_;
};

QLabel* text(const QString& s, double px, const QColor& color, int weight = 400, bool wrap = false) {
    auto* l = new QLabel(s);
    l->setFont(Theme::font(px, weight));
    l->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(color.name(QColor::HexArgb)));
    l->setWordWrap(wrap);
    return l;
}

/// SectionLabel: small caps over a group.
QLabel* smallCaps(const QString& s, double kerning = 1.4) {
    auto* l = new QLabel(s.toUpper());
    QFont f = Theme::label();
    f.setLetterSpacing(QFont::AbsoluteSpacing, kerning);
    l->setFont(f);
    l->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::textFaint().name()));
    return l;
}

/// A rounded box in the field colour (optionally with the stroke), holding rows.
QWidget* box(double radius, bool stroke, QVBoxLayout** inner) {
    auto* w = new QWidget;
    w->setObjectName(QStringLiteral("settingsBox"));
    w->setAttribute(Qt::WA_StyledBackground);
    w->setStyleSheet(QStringLiteral("#settingsBox { background: %1; border-radius: %2px; border: 1px solid %3; }")
                         .arg(Theme::field().name()).arg(radius).arg(stroke ? Theme::stroke().name(QColor::HexArgb) : QStringLiteral("transparent")));
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    *inner = v;
    return w;
}

QWidget* divider(int indent = 0) {
    auto* d = new QWidget;
    d->setFixedHeight(1);
    auto* h = new QHBoxLayout(d);
    h->setContentsMargins(indent, 0, 0, 0);
    auto* line = new QWidget;
    line->setFixedHeight(1);
    line->setStyleSheet(QStringLiteral("background: %1;").arg(Theme::stroke().name(QColor::HexArgb)));
    h->addWidget(line);
    return d;
}

/// SettingsSection: a small grey label over a rounded box of settings.
QWidget* settingsSection(const QString& title, QVBoxLayout** inner) {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(7);
    auto* l = smallCaps(title, 1.5);
    l->setContentsMargins(2, 0, 0, 0);
    v->addWidget(l);
    v->addWidget(box(10, true, inner));
    return w;
}

/// SettingsRow: its name (and a line on what it does) on the left, its control on the right.
QWidget* settingsRow(const QString& title, QLabel** detail, QWidget* control) {
    auto* row = new QWidget;
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(14, 10, 14, 10);
    h->setSpacing(14);
    auto* left = new QVBoxLayout;
    left->setSpacing(2);
    left->addWidget(text(title, 13, Theme::text()));
    if (detail) {
        *detail = text(QString(), 11, Theme::textDim());
        left->addWidget(*detail);
    }
    h->addLayout(left, 1);
    h->addWidget(control);
    return row;
}

/// SegmentedChoice: a segmented switch in Editroom's own greys.
QWidget* segmented(const QStringList& options, std::function<int()> current, std::function<void(int)> pick, bool mono = false) {
    auto* w = new QWidget;
    w->setObjectName(QStringLiteral("segmented"));
    w->setAttribute(Qt::WA_StyledBackground);
    w->setStyleSheet(QStringLiteral("#segmented { background: %1; border-radius: 7px; }").arg(Theme::ink(0.06).name(QColor::HexArgb)));
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(2, 2, 2, 2);
    h->setSpacing(0);
    const QFont f = mono ? Theme::mono(11.5, 400) : Theme::font(12);
    std::vector<Painted*> buttons;
    for (int i = 0; i < options.size(); ++i) {
        const QString name = options[i];
        auto* b = new Painted(QSize(int(std::ceil(QFontMetricsF(f).horizontalAdvance(name))) + 22, 22), {}, w);
        b->setPaint([name, f, current, i](QPainter& p, const QRectF& r, bool) {
            const bool on = current() == i;
            if (on) { p.setPen(Qt::NoPen); p.setBrush(Theme::ink(0.16)); p.drawRoundedRect(r, 5, 5); }
            p.setFont(f);
            p.setPen(on ? Theme::text() : Theme::textDim());
            p.drawText(r, Qt::AlignCenter, name);
        });
        QObject::connect(b, &QAbstractButton::clicked, w, [w, pick, i] { pick(i); for (auto* c : w->findChildren<QAbstractButton*>()) c->update(); });
        h->addWidget(b);
    }
    return w;
}

/// A small switch in the accent colour (macOS's .switch at .small).
class Switch : public QAbstractButton {
public:
    Switch(bool on, std::function<void(bool)> changed, QWidget* parent = nullptr) : QAbstractButton(parent), changed_(std::move(changed)) {
        setCheckable(true);
        setChecked(on);
        setFixedSize(32, 18);
        connect(this, &QAbstractButton::toggled, this, [this](bool v) { if (changed_) changed_(v); update(); });
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setOpacity(isEnabled() ? 1 : 0.4);
        p.setPen(Qt::NoPen);
        p.setBrush(isChecked() ? Theme::accent() : Theme::ink(0.2));
        p.drawRoundedRect(QRectF(rect()), height() / 2.0, height() / 2.0);
        p.setBrush(Qt::white);
        const double d = height() - 4;
        p.drawEllipse(QRectF(isChecked() ? width() - 2 - d : 2, 2, d, d));
    }
private:
    std::function<void(bool)> changed_;
};

/// ToggleRow: a title, a note under it, and a switch.
QWidget* toggleRow(const QString& title, QLabel** note, Switch* sw, bool boxed) {
    auto* row = new QWidget;
    if (boxed) {
        row->setObjectName(QStringLiteral("toggleBox"));
        row->setAttribute(Qt::WA_StyledBackground);
        row->setStyleSheet(QStringLiteral("#toggleBox { background: %1; border-radius: 9px; }").arg(Theme::field().name()));
    }
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(14, 14, 14, 14);
    h->setSpacing(16);
    auto* left = new QVBoxLayout;
    left->setSpacing(3);
    left->addWidget(text(title, 13, Theme::text(), 600));
    *note = text(QString(), 11.5, Theme::textDim(), 400, true);
    left->addWidget(*note);
    h->addLayout(left, 1);
    h->addWidget(sw, 0, Qt::AlignTop);
    return row;
}

/// For AI apps without a Connect button: one prompt to paste into them, which they follow to connect and start.
QString ownAgentPrompt() {
    // An AppImage runs from a temporary mount: the launcher to name is the AppImage itself.
    const QString appImage = qEnvironmentVariable("APPIMAGE");
    const QString launcher = appImage.isEmpty() ? QCoreApplication::applicationFilePath() : appImage;
    const QString endpoint = SettingsDialog::server().endpoint ? SettingsDialog::server().endpoint() : QStringLiteral("http://127.0.0.1:47920/mcp");
    return QStringLiteral("Connect to EditroomLX, the video editor on my computer, and edit only through its MCP tools (never screenshots or clicks). "
                          "Its MCP server runs as the command \"%1\" with the argument --mcp (stdio; it opens EditroomLX when needed), "
                          "or at %2 (Streamable HTTP) while EditroomLX is open. Add it to your MCP settings as \"editroom\" "
                          "(or use the entry if it's already there). Until its tools appear in a new session, call the address directly. "
                          "Then call get_project and list_media, and follow the instructions EditroomLX sends when you connect.")
        .arg(launcher, endpoint);
}

QWidget* ownAgentRow() {
    auto* row = new QWidget;
    row->setObjectName(QStringLiteral("ownAgent"));
    row->setAttribute(Qt::WA_StyledBackground);
    row->setStyleSheet(QStringLiteral("#ownAgent { background: %1; border-radius: 9px; }").arg(Theme::field().name()));
    auto* h = new QHBoxLayout(row);
    h->setContentsMargins(14, 14, 14, 14);
    h->setSpacing(16);
    auto* left = new QVBoxLayout;
    left->setSpacing(3);
    left->addWidget(text(QStringLiteral("Connect another AI app"), 13, Theme::text(), 600));
    left->addWidget(text(QStringLiteral("Using a different AI app? Copy this prompt and paste it in, and it connects itself and can start editing."),
                         11.5, Theme::textDim(), 400, true));
    h->addLayout(left, 1);
    auto* button = new PillButton(QStringLiteral("Copy Prompt"));
    // Always as wide as "Copy Prompt", so the note beside it doesn't rewrap when it says "Copied".
    button->setFixedWidth(button->sizeHint().width());
    button->setObjectName(QStringLiteral("copyPrompt"));
    QObject::connect(button, &QPushButton::clicked, button, [button] {
        QGuiApplication::clipboard()->setText(ownAgentPrompt());
        button->setText(QStringLiteral("Copied"));
        QTimer::singleShot(1500, button, [button] { button->setText(QStringLiteral("Copy Prompt")); });
    });
    h->addWidget(button, 0, Qt::AlignTop);
    row->setGraphicsEffect(new QGraphicsOpacityEffect(row));
    return row;
}

/// ThemePreview: the editor in miniature, in a theme's colours.
void drawThemePreview(QPainter& p, const QRectF& r, const Palette& pal) {
    auto c = [](quint32 hex, double a = 1) { return Theme::hex(hex, a); };
    const double w = r.width(), h = r.height(), x0 = r.left(), y0 = r.top();
    const double top = h * 0.11, split = h * 0.56;
    auto fill = [&](double x, double y, double ww, double hh, const QColor& col, double rad = 0) {
        p.setPen(Qt::NoPen);
        p.setBrush(col);
        p.drawRoundedRect(QRectF(x0 + x, y0 + y, ww, hh), rad, rad);
    };
    fill(0, 0, w, h, c(pal.bg));
    fill(0, 0, w, top, c(pal.panel));
    fill(w * 0.84, top * 0.25, w * 0.12, top * 0.5, c(pal.text), top * 0.25);
    fill(0, top, w * 0.22, split - top, c(pal.panel));
    for (int i = 0; i < 3; ++i) {
        fill(w * 0.025, top + h * 0.06 + i * h * 0.11, w * 0.08, h * 0.07, c(pal.video), 1.5);
        fill(w * 0.12, top + h * 0.085 + i * h * 0.11, w * 0.08, 2, c(pal.textDim, 0.7), 1);
    }
    fill(w * 0.29, top + h * 0.05, w * 0.42, split - top - h * 0.12, Qt::black);
    p.setBrush(c(pal.text));
    p.drawEllipse(QRectF(x0 + w * 0.5 - h * 0.025, y0 + split - h * 0.065, h * 0.05, h * 0.05));
    fill(w * 0.78, top, w * 0.22, split - top, c(pal.panel));
    for (int i = 0; i < 3; ++i) fill(w * 0.81, top + h * 0.08 + i * h * 0.09, w * 0.16, 2, c(pal.ink, 0.12), 1);
    fill(0, split, w, h * 0.07, c(pal.panel));
    for (int i = 0; i < 3; ++i) fill(0, split + h * 0.09 + i * h * 0.12, w, h * 0.1, c(pal.lane));
    auto clip = [&](double x, double y, double ww, quint32 col) {
        fill(x, y, ww, h * 0.1, c(col), 2);
        p.setPen(QPen(c(pal.clipStroke), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(x0 + x + 0.5, y0 + y + 0.5, ww - 1, h * 0.1 - 1), 2, 2);
    };
    for (auto [cx, cw] : {std::pair{0.04, 0.2}, std::pair{0.25, 0.28}, std::pair{0.54, 0.16}}) {
        clip(w * cx, split + h * 0.09, w * cw, pal.video);
        clip(w * cx, split + h * 0.21, w * cw, pal.audio);
    }
    clip(w * 0.04, split + h * 0.33, w * 0.66, pal.audio);
    fill(w * 0.36, split, 1.5, h - split, c(pal.accent));
}

/// ThemeChoice: a theme's picture (Auto: Light on the left, Dark on the right), and its name.
class ThemeChoice : public QAbstractButton {
public:
    ThemeChoice(AppTheme t, std::function<AppTheme()> current, QWidget* parent) : QAbstractButton(parent), theme_(t), current_(std::move(current)) {
        setFixedHeight(56 + 6 + 7 + 16);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool selected = current_() == theme_;
        const QRectF outer(1, 1, width() - 2, 56 + 6 - 2);
        const QRectF pic = outer.adjusted(2, 2, -2, -2);
        QPainterPath clip;
        clip.addRoundedRect(pic, 8, 8);
        p.save();
        p.setClipPath(clip);
        if (theme_ == AppTheme::automatic) {
            drawThemePreview(p, pic, Palette::light);
            p.setClipRect(QRectF(pic.center().x(), pic.top(), pic.width() / 2, pic.height()), Qt::IntersectClip);
            drawThemePreview(p, pic, Palette::dark);
        } else {
            const Palette& pal = theme_ == AppTheme::dark ? Palette::dark : theme_ == AppTheme::grey ? Palette::grey : theme_ == AppTheme::amber ? Palette::amber : Palette::light;
            drawThemePreview(p, pic, pal);
        }
        p.restore();
        p.setPen(QPen(Theme::ink(0.12), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(pic.adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
        if (selected || underMouse()) {
            p.setPen(QPen(selected ? Theme::accent() : Theme::ink(0.25), 2));
            p.drawRoundedRect(outer, 10, 10);
        }
        p.setFont(Theme::font(11.5, selected ? 600 : 400));
        p.setPen(selected ? Theme::text() : Theme::textDim());
        p.drawText(QRectF(0, outer.bottom() + 7, width(), 16), Qt::AlignHCenter | Qt::AlignTop, Theme::name(theme_));
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    AppTheme theme_;
    std::function<AppTheme()> current_;
};

/// KeyCap: one shortcut, as a key.
QWidget* keyCap(const QString& s) {
    auto* l = new QLabel(s);
    l->setFont(Theme::font(11.5, 500));
    l->setAlignment(Qt::AlignCenter);
    l->setMinimumWidth(24);
    l->setFixedHeight(22);
    l->setStyleSheet(QStringLiteral("QLabel { color: %1; background: %2; border: 1px solid %3; border-radius: 5px; padding: 0 7px; }")
                         .arg(Theme::text().name(), Theme::raised().name(), Theme::ink(0.1).name(QColor::HexArgb)));
    return l;
}

/// A settings page: its name at the top of what scrolls (the tab above already says where you are), then a column of
/// its sections, `spacing` apart, in `inner`.
QWidget* page(const QString& title, int spacing, QVBoxLayout** inner) {
    auto* content = new QWidget;
    auto* outer = new QVBoxLayout(content);
    outer->setContentsMargins(24, 16, 24, 16);
    outer->setSpacing(0);
    auto* t = text(title, 20, Theme::text(), 600);
    t->setContentsMargins(0, 4, 0, 16);
    outer->addWidget(t);
    auto* body = new QWidget;
    *inner = new QVBoxLayout(body);
    (*inner)->setContentsMargins(0, 0, 0, 0);
    (*inner)->setSpacing(spacing);
    outer->addWidget(body);
    outer->addStretch(1);
    return content;
}

QWidget* scrolled(QWidget* content) {
    auto* s = new QScrollArea;
    s->setFrameShape(QFrame::NoFrame);
    s->setWidgetResizable(true);
    s->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    s->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
    s->setWidget(content);
    return s;
}

} // namespace

SettingsDialog::SettingsDialog(Controller& c, ShortcutStore& keys, QWidget* parent) : QDialog(parent), c_(c), keys_(keys) {
    setWindowTitle(QStringLiteral("Settings"));
    setFixedSize(600, 640);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    // Its own tab row, like a Mac app's Settings toolbar: icon over name, a soft backing on the chosen one.
    tabRow_ = new QWidget;
    auto* th = new QHBoxLayout(tabRow_);
    th->setContentsMargins(0, 6, 0, 6);
    th->setSpacing(2);
    th->addStretch(1);
    struct T { Tab tab; const char* name; const char* symbol; };
    for (const T& t : {T{Tab::general, "General", "gearshape"}, T{Tab::shortcuts, "Shortcuts", "keyboard"}, T{Tab::magic, "Magic", "wand.and.sparkles"},
                       T{Tab::updates, "Updates", "arrow.down.circle"}}) {
        const Tab tab = t.tab;
        const QString name = QLatin1String(t.name), symbol = QLatin1String(t.symbol);
        const QFont f = Theme::font(13);
        const int w = std::max(48, int(std::ceil(QFontMetricsF(f).horizontalAdvance(name))) + 20);
        auto* b = new Painted(QSize(w, 26 + 3 + 17 + 10), [this, tab, name, symbol, f](QPainter& p, const QRectF& r, bool hovering) {
            const bool selected = tab_ == tab;
            if (selected || hovering) { p.setPen(Qt::NoPen); p.setBrush(Theme::ink(selected ? 0.1 : 0.05)); p.drawRoundedRect(r, 8, 8); }
            const QColor col = selected ? Theme::text() : Theme::textDim();
            Symbols::draw(p, symbol, QPointF(r.center().x(), 5 + 13), 20, col, 400);
            p.setFont(f);
            p.setPen(col);
            p.drawText(QRectF(0, 5 + 26 + 3, r.width(), 17), Qt::AlignHCenter | Qt::AlignTop, name);
        }, tabRow_);
        connect(b, &QAbstractButton::clicked, this, [this, tab] { showTab(tab); });
        th->addWidget(b);
    }
    th->addStretch(1);
    v->addWidget(tabRow_);
    v->addWidget(divider());
    // Each tab is a page: its title is the first thing in it and scrolls away with the rest.
    pages_ = new QStackedWidget;
    pages_->addWidget(general());
    pages_->addWidget(shortcuts());
    pages_->addWidget(magic());
    pages_->addWidget(updates());
    v->addWidget(pages_, 1);
    // General was called Appearance, and may still be the tab kept from then.
    const QString kept = QSettings().value(QStringLiteral("settingsTab"), QStringLiteral("shortcuts")).toString();
    showTab(kept == QStringLiteral("general") || kept == QStringLiteral("appearance") ? Tab::general
         : kept == QStringLiteral("magic") ? Tab::magic : kept == QStringLiteral("updates") ? Tab::updates : Tab::shortcuts);
}

void SettingsDialog::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Theme::panel());
}

void SettingsDialog::showTab(Tab t) {
    tab_ = t;
    recording_.reset();
    static const char* keys[] = {"general", "shortcuts", "magic", "updates"};
    QSettings().setValue(QStringLiteral("settingsTab"), QLatin1String(keys[int(t)]));
    pages_->setCurrentIndex(int(t));
    for (auto* b : tabRow_->findChildren<QAbstractButton*>()) b->update();
    if (t == Tab::shortcuts) fillShortcuts();
}

// MARK: General

QWidget* SettingsDialog::general() {
    QVBoxLayout* v = nullptr;
    QWidget* w = page(QStringLiteral("General"), 18, &v);
    QVBoxLayout* inner;
    v->addWidget(settingsSection(QStringLiteral("Theme"), &inner));
    {
        auto* row = new QWidget;
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(10, 12, 10, 10);
        h->setSpacing(10);
        for (AppTheme t : {AppTheme::automatic, AppTheme::dark, AppTheme::grey, AppTheme::amber, AppTheme::light}) {
            auto* choice = new ThemeChoice(t, [] { return Theme::saved(); }, row);
            connect(choice, &QAbstractButton::clicked, this, [this, t, row] {
                Theme::save(t);
                Theme::setCurrent(t);
                for (auto* b : row->findChildren<QAbstractButton*>()) b->update();
                emit themeChanged();
            });
            h->addWidget(choice);
        }
        inner->addWidget(row);
    }
    v->addWidget(settingsSection(QStringLiteral("View"), &inner));
    inner->addWidget(settingsRow(QStringLiteral("Media"), nullptr,
                                 segmented({QStringLiteral("Thumbnails"), QStringLiteral("List")}, [] { return mediaLayout() == MediaLayout::list ? 1 : 0; },
                                           [this](int i) {
                                               setMediaLayout(i == 1 ? MediaLayout::list : MediaLayout::thumbnails);
                                               emit c_.model().mediaSelectionChanged();
                                           })));
    inner->addWidget(divider());
    inner->addWidget(settingsRow(QStringLiteral("Show time as"), nullptr,
                                 segmented({QStringLiteral("00:00:05:15"), QStringLiteral("0:05.50")},
                                           [] { return Timecode::currentStyle() == TimeStyle::simple ? 1 : 0; },
                                           [this](int i) {
                                               const TimeStyle s = i == 1 ? TimeStyle::simple : TimeStyle::timecode;
                                               Timecode::setCurrentStyle(s);
                                               QSettings().setValue(QLatin1String(Timecode::styleKey), i == 1 ? QStringLiteral("simple") : QStringLiteral("timecode"));
                                               emit c_.model().changed();
                                           }, true)));
    v->addWidget(settingsSection(QStringLiteral("Saving"), &inner));
    QLabel* detail = nullptr;
    auto setDetail = [](QLabel* d, bool on) {
        d->setText(on ? QStringLiteral("Saved projects save themselves as you edit.") : QStringLiteral("Projects change only when you save (Ctrl+S)."));
    };
    auto* sw = new Switch(EditorModel::autosaves(), {});
    inner->addWidget(settingsRow(QStringLiteral("Auto-save"), &detail, sw));
    setDetail(detail, EditorModel::autosaves());
    connect(sw, &QAbstractButton::toggled, this, [detail, setDetail](bool on) {
        QSettings().setValue(QLatin1String(EditorModel::autosaveKey), on);
        setDetail(detail, on);
    });
    // Speech: Editroom's speech model (the Mac's comes with macOS; here it's downloaded once, when asked for).
    v->addWidget(settingsSection(QStringLiteral("On this computer"), &inner));
    {
        QLabel* sdetail = nullptr;
        auto* button = new PillButton(QString());
        inner->addWidget(settingsRow(QStringLiteral("Hear what's said in clips"), &sdetail, button));
        auto refresh = [this, sdetail, button] {
            const bool have = Transcripts::available();
            const bool busy = c_.transcripts().downloading();
            sdetail->setText(have ? QStringLiteral("For captions, Magic and searching what's said.")
                             : busy ? QStringLiteral("Downloading…")
                                    : QStringLiteral("About 150 MB, downloaded once. Runs on this computer."));
            button->setText(have ? QStringLiteral("Remove") : QStringLiteral("Download"));
            button->setEnabled(!busy);
        };
        refresh();
        connect(button, &QPushButton::clicked, this, [this, refresh] {
            if (Transcripts::available()) {
                if (Alert::run(this, QStringLiteral("Remove the speech model?"),
                               QStringLiteral("Transcripts already made are kept. New ones need the model downloaded again."),
                               {QStringLiteral("Remove"), QStringLiteral("Cancel")}) == 0) QFile::remove(Transcripts::modelPath());
            } else {
                c_.downloadSpeechModel();
            }
            refresh();
        });
        connect(&c_.transcripts(), &Transcripts::modelInstalled, this, refresh);
        connect(&c_, &Controller::importChanged, this, refresh);
    }
    // What clips show, for Media search and Magic ("pool", "beach"): the Mac's comes with macOS.
    inner->addWidget(divider());
    {
        QLabel* sdetail = nullptr;
        auto* button = new PillButton(QString());
        inner->addWidget(settingsRow(QStringLiteral("See what's in clips"), &sdetail, button));
        auto refresh = [this, sdetail, button] {
            const bool have = SceneTagStore::available(), runtime = SceneTagStore::runtimeAvailable();
            const bool busy = c_.scenes().downloading();
            sdetail->setText(!runtime ? QStringLiteral("Needs ONNX Runtime (libonnxruntime).")
                             : have ? QStringLiteral("So Media search finds a pool, a beach or a dog.")
                             : busy ? QStringLiteral("Downloading…")
                                    : QStringLiteral("About 150 MB, downloaded once. Runs on this computer."));
            button->setText(have ? QStringLiteral("Remove") : QStringLiteral("Download"));
            button->setEnabled(!busy && (runtime || have));
        };
        refresh();
        connect(button, &QPushButton::clicked, this, [this, refresh] {
            if (SceneTagStore::available()) {
                if (Alert::run(this, QStringLiteral("Remove the scene model?"),
                               QStringLiteral("What's already been seen in clips is kept. New clips need the model downloaded again."),
                               {QStringLiteral("Remove"), QStringLiteral("Cancel")}) == 0)
                    for (const QString& f : SceneTagStore::modelFiles()) QFile::remove(SceneTagStore::modelFolder() + u'/' + f);
            } else {
                c_.downloadSceneModel();
            }
            refresh();
        });
        connect(&c_.scenes(), &SceneTagStore::modelInstalled, this, refresh);
        connect(&c_, &Controller::importChanged, this, refresh);
    }
    v->addWidget(settingsSection(QStringLiteral("Transcription"), &inner));
    inner->addWidget(speechLanguageRow());
    v->addWidget(settingsSection(QStringLiteral("Export"), &inner));
    {
        QLabel* fdetail = nullptr;
        auto* fsw = new Switch(QSettings().value(QLatin1String(FCPXMLExporter::enabledKey), false).toBool(),
                               [](bool on) { QSettings().setValue(QLatin1String(FCPXMLExporter::enabledKey), on); });
        inner->addWidget(settingsRow(QStringLiteral("FCPXML timeline"), &fdetail, fsw));
        fdetail->setText(QStringLiteral("Adds FCPXML (.fcpxml) to the Export format list for Final Cut Pro and DaVinci Resolve."));
    }
    return scrolled(w);
}

// MARK: Shortcuts

QWidget* SettingsDialog::shortcuts() {
    auto* w = new QWidget;
    auto* v = new QVBoxLayout(w);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    // The title and the search field scroll with the list; the bar under it stays.
    auto* scroll = new QWidget;
    auto* sv = new QVBoxLayout(scroll);
    sv->setContentsMargins(24, 16, 24, 16);
    sv->setSpacing(0);
    auto* title = text(QStringLiteral("Shortcuts"), 20, Theme::text(), 600);
    title->setContentsMargins(0, 4, 0, 16);
    sv->addWidget(title);
    auto* searchRow = new QWidget;
    auto* sr = new QHBoxLayout(searchRow);
    sr->setContentsMargins(0, 0, 0, 16);
    auto* search = new QLineEdit;
    search->setPlaceholderText(QStringLiteral("Search shortcuts"));
    search->setFont(Theme::font(12.5));
    search->setFixedHeight(30);
    search->setTextMargins(22, 0, 0, 0);
    search->setStyleSheet(QStringLiteral("QLineEdit { background: %1; color: %2; border: none; border-radius: 8px; padding: 0 8px; }")
                              .arg(Theme::field().name(), Theme::text().name()));
    auto* glass = new Painted(QSize(14, 14), [](QPainter& p, const QRectF& r, bool) {
        Symbols::draw(p, QStringLiteral("magnifyingglass"), r.center(), 11, Theme::textFaint(), 500);
    }, search);
    glass->setAttribute(Qt::WA_TransparentForMouseEvents);
    glass->move(10, 8);
    connect(search, &QLineEdit::textChanged, this, [this](const QString& s) { shortcutSearch_ = s; fillShortcuts(); });
    sr->addWidget(search);
    sv->addWidget(searchRow);
    auto* list = new QWidget;
    shortcutList_ = new QVBoxLayout(list);
    shortcutList_->setContentsMargins(0, 0, 0, 0);
    shortcutList_->setSpacing(18);
    sv->addWidget(list);
    sv->addStretch(1);
    v->addWidget(scrolled(scroll), 1);
    v->addWidget(divider());
    auto* foot = new QWidget;
    foot->setFixedHeight(52);
    auto* fh = new QHBoxLayout(foot);
    fh->setContentsMargins(24, 0, 24, 0);
    shortcutNote_ = text(QString(), 11.5, Theme::textDim(), 400, true);
    fh->addWidget(shortcutNote_, 1);
    auto* restore = new PillButton(QStringLiteral("Restore Defaults"));
    restoreDefaults_ = restore;
    connect(restore, &QPushButton::clicked, this, [this] { recording_.reset(); keys_.resetAll(); fillShortcuts(); emit shortcutsChanged(); });
    fh->addWidget(restore);
    v->addWidget(foot);
    return w;
}

void SettingsDialog::setNote(const QString& n) {
    note_ = n;
    fillShortcuts();
    // The note goes after a while.
    QTimer::singleShot(6000, this, [this, n] { if (note_ == n) { note_.clear(); fillShortcuts(); } });
}

void SettingsDialog::fillShortcuts() {
    if (!shortcutList_) return;
    while (QLayoutItem* it = shortcutList_->takeAt(0)) {
        if (it->widget()) { it->widget()->hide(); it->widget()->deleteLater(); }
        delete it;
    }
    const QString q = shortcutSearch_.trimmed().toLower();
    auto matches = [&](ShortcutAction a) {
        if (q.isEmpty()) return true;
        if (Shortcut::title(a).toLower().contains(q)) return true;
        for (const auto& k : keys_.combos(a)) if (k.display().toLower().contains(q)) return true;
        return false;
    };
    // The skimming choice under Play / Pause shows with it, and for searches about skimming.
    bool showsSkim = matches(ShortcutAction::playPause);
    if (!q.isEmpty()) for (const QString& w : {QStringLiteral("skim"), QStringLiteral("playhead"), QStringLiteral("space")}) if (w.startsWith(q) || q.startsWith(w)) showsSkim = true;
    auto skimRow = [] {
        auto* row = new QWidget;
        row->setFixedHeight(34);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(24, 0, 12, 0);
        h->addWidget(text(QStringLiteral("↳  While skimming, play from"), 12, Theme::textDim()));
        h->addStretch(1);
        h->addWidget(segmented({QStringLiteral("Playhead"), QStringLiteral("Skimmer")},
                               [] { return QSettings().value(QLatin1String(EditorModel::playFromSkimmerKey), true).toBool() ? 1 : 0; },
                               [](int i) { QSettings().setValue(QLatin1String(EditorModel::playFromSkimmerKey), i == 1); }));
        return row;
    };
    for (const QString& group : Shortcut::groups()) {
        std::vector<ShortcutAction> actions;
        for (auto a : Shortcut::allCases()) if (Shortcut::group(a) == group && matches(a)) actions.push_back(a);
        const bool skim = group == Shortcut::group(ShortcutAction::playPause) && showsSkim;
        if (actions.empty() && !skim) continue;
        auto* section = new QWidget;
        auto* sv = new QVBoxLayout(section);
        sv->setContentsMargins(0, 0, 0, 0);
        sv->setSpacing(4);
        auto* label = smallCaps(group);
        label->setContentsMargins(10, 0, 0, 0);
        sv->addWidget(label);
        QVBoxLayout* inner;
        sv->addWidget(box(9, false, &inner));
        if (skim && std::find(actions.begin(), actions.end(), ShortcutAction::playPause) == actions.end()) inner->addWidget(skimRow());
        for (auto a : actions) {
            const bool recording = recording_ == a;
            auto* row = new Painted(QSize(10, 34), [recording](QPainter& p, const QRectF& r, bool hovering) {
                if (hovering || recording) { p.setPen(Qt::NoPen); p.setBrush(Theme::ink(0.05)); p.drawRoundedRect(r, 7, 7); }
            });
            row->setMinimumWidth(0);
            row->setMaximumWidth(QWIDGETSIZE_MAX);
            row->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(12, 0, 12, 0);
            h->setSpacing(8);
            auto* name = text(Shortcut::title(a), 12.5, Theme::text());
            name->setAttribute(Qt::WA_TransparentForMouseEvents);
            h->addWidget(name);
            if (keys_.isChanged(a)) {
                auto* dot = new Painted(QSize(5, 5), [](QPainter& p, const QRectF& r, bool) { p.setPen(Qt::NoPen); p.setBrush(Theme::accent()); p.drawEllipse(r); });
                dot->setToolTip(QStringLiteral("Changed from the default"));
                h->addWidget(dot);
            }
            h->addStretch(1);
            if (recording) {
                auto* press = new QLabel(QStringLiteral("Press keys…"));
                press->setFont(Theme::font(11.5, 600));
                press->setFixedHeight(22);
                press->setStyleSheet(QStringLiteral("QLabel { color: %1; background: %2; border: 1px solid %3; border-radius: 11px; padding: 0 10px; }")
                                         .arg(Theme::text().name(), alpha(Theme::accent(), 0.25).name(QColor::HexArgb), alpha(Theme::accent(), 0.8).name(QColor::HexArgb)));
                press->setAttribute(Qt::WA_TransparentForMouseEvents);
                h->addWidget(press);
            } else if (keys_.combos(a).empty()) {
                auto* none = text(QStringLiteral("None"), 11.5, Theme::textFaint());
                none->setAttribute(Qt::WA_TransparentForMouseEvents);
                h->addWidget(none);
            } else {
                for (const auto& k : keys_.combos(a)) {
                    auto* cap = keyCap(k.display());
                    cap->setAttribute(Qt::WA_TransparentForMouseEvents);
                    h->addWidget(cap);
                }
            }
            connect(row, &QAbstractButton::clicked, this, [this, a] {
                setFocus();
                if (recording_ == a) { recording_.reset(); fillShortcuts(); } else startRecording(a);
            });
            row->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(row, &QWidget::customContextMenuRequested, this, [this, a, row](QPoint at) {
                QMenu menu(this);
                menu.addAction(QStringLiteral("Change Shortcut"), this, [this, a] { setFocus(); startRecording(a); });
                menu.addAction(QStringLiteral("Remove Shortcut"), this, [this, a] { keys_.clear(a); fillShortcuts(); emit shortcutsChanged(); })
                    ->setEnabled(!keys_.combos(a).empty());
                QStringList defaults;
                for (const auto& k : Shortcut::defaults(a)) defaults << k.display();
                menu.addAction(QStringLiteral("Restore Default (%1)").arg(defaults.join(QStringLiteral(", "))), this,
                               [this, a] { keys_.reset(a); fillShortcuts(); emit shortcutsChanged(); })->setEnabled(keys_.isChanged(a));
                menu.exec(row->mapToGlobal(at));
            });
            inner->addWidget(row);
            if (a == ShortcutAction::playPause && skim) inner->addWidget(skimRow());
        }
        shortcutList_->addWidget(section);
    }
    shortcutList_->addStretch(1);
    shortcutNote_->setText(!note_.isEmpty() ? note_ : recording_ ? QStringLiteral("Press the new shortcut, or Esc to cancel.")
                                                                 : QStringLiteral("Click a shortcut to change it. Right-click for more."));
    shortcutNote_->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg((!note_.isEmpty() ? Theme::text() : Theme::textDim()).name()));
    bool anyChanged = false;
    for (auto a : Shortcut::allCases()) anyChanged = anyChanged || keys_.isChanged(a);
    restoreDefaults_->setEnabled(anyChanged);
}

void SettingsDialog::startRecording(ShortcutAction a) {
    recording_ = a;
    qApp->removeEventFilter(this);
    qApp->installEventFilter(this);
    fillShortcuts();
}

bool SettingsDialog::eventFilter(QObject* o, QEvent* e) {
    if (!recording_) { qApp->removeEventFilter(this); return QDialog::eventFilter(o, e); }
    // Shortcuts (menus, the dialog's own) don't fire while a key is being recorded: it's taken here instead.
    if (e->type() == QEvent::ShortcutOverride) { e->accept(); return true; }
    if (e->type() == QEvent::KeyPress) {
        auto* k = static_cast<QKeyEvent*>(e);
        if (auto* w = qobject_cast<QWidget*>(o); w && w->window() == this) { record(k); return true; }
    }
    return QDialog::eventFilter(o, e);
}

void SettingsDialog::keyPressEvent(QKeyEvent* e) {
    // File › Close's shortcut closes Settings when it's in front (Ctrl+W, as on the Mac's ⌘W).
    if (!recording_ && e->key() == Qt::Key_W && (e->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier) { close(); return; }
    if (!recording_) return QDialog::keyPressEvent(e);
    record(e);
}

void SettingsDialog::record(QKeyEvent* e) {
    if (!recording_) return;
    if (e->key() == Qt::Key_Shift || e->key() == Qt::Key_Control || e->key() == Qt::Key_Alt || e->key() == Qt::Key_Meta) return;
    const ShortcutAction a = *recording_;
    recording_.reset();
    qApp->removeEventFilter(this);
    // Escape cancels.
    if (e->key() != Qt::Key_Escape) {
        if (auto combo = KeyCombo::fromKey(e->key(), e->text(), int(e->modifiers()))) {
            // A combo given to one action is taken from any other.
            if (auto taken = keys_.set(a, *combo)) {
                const QString t = Shortcut::title(*taken);
                setNote(QStringLiteral("%1 was %2's shortcut, so %2 no longer has it.").arg(combo->display(), t));
            }
            emit shortcutsChanged();
        }
    }
    fillShortcuts();
}

// MARK: Magic

QWidget* SettingsDialog::magic() {
    QVBoxLayout* v = nullptr;
    QWidget* content = page(QStringLiteral("Magic"), 22, &v);
    QSettings s;
    {
        auto* group = new QWidget;
        auto* gv = new QVBoxLayout(group);
        gv->setContentsMargins(0, 0, 0, 0);
        gv->setSpacing(8);
        gv->addWidget(smallCaps(QStringLiteral("Magic")));
        QVBoxLayout* inner;
        gv->addWidget(box(9, false, &inner));
        QLabel* n1;
        QLabel* n2;
        auto* showWork = new Switch(s.value(QStringLiteral("magicShowWork"), true).toBool(), [](bool on) { QSettings().setValue(QStringLiteral("magicShowWork"), on); });
        auto* enable = new Switch(s.value(QStringLiteral("magicEnabled"), true).toBool(), {});
        inner->addWidget(toggleRow(QStringLiteral("Enable Magic"), &n1, enable, false));
        inner->addWidget(divider());
        QWidget* showRow = toggleRow(QStringLiteral("Show Magic at work"), &n2, showWork, false);
        inner->addWidget(showRow);
        n1->setText(QStringLiteral("Magic makes an edit for you: a quick cut on this computer, or one Claude, ChatGPT or Gemini works out from what you ask. Off hides the Magic button."));
        n2->setText(QStringLiteral("Watch the cursors make the edit. Off, the edit appears at once, as one step you can undo."));
        auto dim = [showRow, showWork](bool on) { showWork->setEnabled(on); showRow->setEnabled(on); showRow->setStyleSheet(on ? QString() : QStringLiteral("QLabel { color: %1; }").arg(Theme::textFaint().name())); };
        dim(enable->isChecked());
        connect(enable, &QAbstractButton::toggled, this, [this, dim](bool on) {
            QSettings().setValue(QStringLiteral("magicEnabled"), on);
            dim(on);
            emit magicEnabledChanged(on);
        });
        v->addWidget(group);
    }
    {
        auto* group = new QWidget;
        auto* gv = new QVBoxLayout(group);
        gv->setContentsMargins(0, 0, 0, 0);
        gv->setSpacing(8);
        // AI, and on the right whether each is offered in Magic.
        auto* heads = new QHBoxLayout;
        heads->addWidget(smallCaps(QStringLiteral("AI")));
        heads->addStretch();
        auto* inMagic = smallCaps(QStringLiteral("In Magic"));
        heads->addWidget(inMagic);
        heads->addSpacing(14);
        gv->addLayout(heads);
        QVBoxLayout* inner;
        gv->addWidget(box(9, false, &inner));
        auto switches = std::make_shared<std::vector<std::pair<QString, Switch*>>>();
        auto syncSwitches = [switches] {
            // The last one showing stays.
            const QStringList shown = magicShown();
            const bool on = QSettings().value(QStringLiteral("magicEnabled"), true).toBool();
            for (auto& [raw, sw] : *switches) {
                QSignalBlocker b(sw);
                sw->setChecked(shown.contains(raw));
                sw->setEnabled(on && !(shown.contains(raw) && shown.size() == 1));
            }
        };
        auto addSwitch = [this, switches, syncSwitches](const QString& raw) {
            auto* sw = new Switch(magicShown().contains(raw), {});
            connect(sw, &QAbstractButton::toggled, this, [raw, syncSwitches](bool want) {
                static const QStringList order{"claude", "chatgpt", "gemini", "local"};
                const QStringList shown = magicShown();
                QStringList next;
                for (const QString& t : order) if (t == raw ? want : shown.contains(t)) next << t;
                setMagicShown(next);
                syncSwitches();
            });
            switches->push_back({raw, sw});
            return sw;
        };
        auto link = [](const QString& title) {
            auto* l = new QLabel(QStringLiteral("<a href=\"#\" style=\"color:%1;\">%2</a>").arg(Theme::text().name(), title));
            l->setFont(Theme::font(11.5, 500));
            l->setTextInteractionFlags(Qt::TextBrowserInteraction);
            return l;
        };
        bool first = true;
        for (const AgentApp& app : agentApps()) {
            if (!first) inner->addWidget(divider(58));
            first = false;
            auto* row = new QWidget;
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(14, 11, 14, 11);
            h->setSpacing(12);
            auto* icon = new Painted(QSize(32, 32), [](QPainter& p, const QRectF& r, bool) {
                p.setPen(Qt::NoPen);
                p.setBrush(Theme::raised());
                p.drawRoundedRect(r, 7, 7);
                Symbols::draw(p, QStringLiteral("wand.and.sparkles"), r.center(), 14, Theme::textDim(), 500);
            }, row);
            icon->setAttribute(Qt::WA_TransparentForMouseEvents);
            h->addWidget(icon);
            auto* texts = new QVBoxLayout;
            texts->setSpacing(2);
            auto* top = new QHBoxLayout;
            top->setSpacing(6);
            top->addWidget(text(app.name, 13, Theme::text(), 600));
            // Connected: a green dot. Otherwise a quiet word or two.
            auto* badge = new QLabel;
            badge->setFont(Theme::font(10.5, 600));
            top->addWidget(badge);
            top->addStretch();
            texts->addLayout(top);
            auto* detail = new QHBoxLayout;
            detail->setSpacing(4);
            auto* note = text(QString(), 11.5, Theme::textDim(), 400);
            auto* act = link(QString());
            detail->addWidget(note);
            detail->addWidget(act);
            detail->addStretch();
            texts->addLayout(detail);
            h->addLayout(texts, 1);
            h->addWidget(addSwitch(app.raw));
            auto refresh = [app, note, act, badge, link] {
                const bool inst = app.installed(), on = inst && app.connected();
                if (on) {
                    badge->setText(QStringLiteral("<span style=\"color:#7FC48A;\">●</span>"));
                    badge->setToolTip(QStringLiteral("Connected"));
                } else {
                    badge->setText(inst ? QStringLiteral("Not connected") : QStringLiteral("Not on this computer"));
                    badge->setStyleSheet(QStringLiteral("color: %1; background: %2; border-radius: 8px; padding: 1px 7px;").arg(Theme::textDim().name(), Theme::ink(0.07).name(QColor::HexArgb)));
                }
                note->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::textDim().name()));
                QString word;
                if (!inst) { note->setText(QString()); word = QStringLiteral("Get %1").arg(app.via); }
                else if (on && app.runnable && !app.runnable()) { note->setText(QStringLiteral("For Magic, also")); word = QStringLiteral("get the %1 CLI").arg(app.via); }
                else if (on) { note->setText(QStringLiteral("Through %1 ·").arg(app.via)); word = QStringLiteral("Disconnect"); }
                else { note->setText(QStringLiteral("Uses your %1 plan through %2 ·").arg(app.plan, app.via)); word = QStringLiteral("Connect"); }
                act->setText(QStringLiteral("<a href=\"#\" style=\"color:%1;\">%2</a>").arg(Theme::text().name(), word));
                act->setProperty("word", word);
                note->setVisible(!note->text().isEmpty());
            };
            refresh();
            connect(act, &QLabel::linkActivated, this, [app, note, act, refresh] {
                const QString word = act->property("word").toString();
                if (word.startsWith(QStringLiteral("Get "))) { QDesktopServices::openUrl(QUrl(app.download)); return; }
                if (word.startsWith(QStringLiteral("get the "))) { QDesktopServices::openUrl(QUrl(app.runnableDownload)); return; }
                QString err;
                const bool wasOn = app.connected();
                // Connecting an app means letting AI apps in.
                if (!wasOn && server().enabled && !server().enabled()) server().setEnabled(true);
                const bool ok = wasOn ? app.disconnect(&err) : app.connect(&err);
                refresh();
                if (!ok) {
                    note->setText(err.isEmpty() ? QStringLiteral("Couldn't connect.") : err);
                    note->setStyleSheet(QStringLiteral("color: #E5735C; background: transparent;"));
                    note->setVisible(true);
                    act->setText(QStringLiteral("<a href=\"#\" style=\"color:%1;\">Try again</a>").arg(Theme::text().name()));
                    act->setProperty("word", QStringLiteral("Connect"));
                }
            });
            inner->addWidget(row);
        }
        {
            // Local: quick cuts made on this computer, nothing to connect.
            inner->addWidget(divider(58));
            auto* row = new QWidget;
            auto* h = new QHBoxLayout(row);
            h->setContentsMargins(14, 11, 14, 11);
            h->setSpacing(12);
            auto* icon = new Painted(QSize(32, 32), [](QPainter& p, const QRectF& r, bool) {
                p.setPen(Qt::NoPen);
                p.setBrush(Theme::well());
                p.drawRoundedRect(r, 8, 8);
                Symbols::draw(p, QStringLiteral("scissors"), r.center(), 14, Theme::text(), 600);
            }, row);
            icon->setAttribute(Qt::WA_TransparentForMouseEvents);
            h->addWidget(icon);
            auto* texts = new QVBoxLayout;
            texts->setSpacing(2);
            texts->addWidget(text(QStringLiteral("Local"), 13, Theme::text(), 600));
            texts->addWidget(text(QStringLiteral("Quick cuts, on this computer"), 11.5, Theme::textDim(), 400));
            h->addLayout(texts, 1);
            h->addWidget(addSwitch(QStringLiteral("local")));
            inner->addWidget(row);
        }
        syncSwitches();
        connect(this, &SettingsDialog::magicEnabledChanged, this, [syncSwitches](bool) { syncSwitches(); });
        gv->addWidget(text(QStringLiteral("Connected apps use your own plan with each app; no API key needed. Disconnecting stops EditroomLX answering that app, for Magic and for edits you ask for in the app."),
                           11, Theme::textFaint(), 400, true));
        v->addWidget(group);
    }
    {
        auto* group = new QWidget;
        auto* gv = new QVBoxLayout(group);
        gv->setContentsMargins(0, 0, 0, 0);
        gv->setSpacing(8);
        gv->addWidget(smallCaps(QStringLiteral("Editing from other apps")));
        QLabel* note;
        const bool on = server().enabled ? server().enabled() : s.value(QStringLiteral("agentsEnabled"), true).toBool();
        auto* sw = new Switch(on, {});
        gv->addWidget(toggleRow(QStringLiteral("Let AI apps edit in EditroomLX"), &note, sw, true));
        QWidget* own = ownAgentRow();
        gv->addWidget(own);
        auto* problem = text(QString(), 11.5, QColor(0xE5, 0x73, 0x5C), 400, true);
        gv->addWidget(problem);
        auto* working = text(QString(), 11.5, Theme::textDim());
        gv->addWidget(working);
        auto refresh = [note, problem, working, sw, own] {
            const bool enabled = sw->isChecked();
            own->setEnabled(enabled);
            auto* fade = qobject_cast<QGraphicsOpacityEffect*>(own->graphicsEffect());
            if (fade) fade->setOpacity(enabled ? 1 : 0.4);
            note->setText(enabled ? QStringLiteral("On: connected apps can edit here, with their own cursor, and every change can be undone. Only apps on this computer can reach EditroomLX.")
                                  : QStringLiteral("Off: no app can reach EditroomLX, and Magic only makes quick cuts on this computer."));
            const QString p = server().problem ? server().problem() : QString();
            problem->setText(p);
            problem->setVisible(enabled && !p.isEmpty());
            // Only agents that have done something in the last minute.
            const QStringList active = server().active ? server().active() : QStringList();
            working->setText(QStringLiteral("Working now: ") + active.join(QStringLiteral(", ")));
            working->setVisible(!active.isEmpty());
        };
        refresh();
        connect(sw, &QAbstractButton::toggled, this, [refresh](bool v2) {
            QSettings().setValue(QStringLiteral("agentsEnabled"), v2);
            if (server().setEnabled) server().setEnabled(v2);
            refresh();
        });
        auto* timer = new QTimer(group);
        timer->setInterval(5000);
        connect(timer, &QTimer::timeout, group, refresh);
        timer->start();
        v->addWidget(group);
    }
    v->addStretch(1);
    return scrolled(content);
}

// MARK: Updates

QWidget* SettingsDialog::updates() {
    QVBoxLayout* v = nullptr;
    QWidget* content = page(QStringLiteral("Updates"), 16, &v);
    auto card = [](const QString& title, QVBoxLayout** inner) {
        auto* w = new QWidget;
        w->setObjectName(QStringLiteral("card"));
        w->setAttribute(Qt::WA_StyledBackground);
        w->setStyleSheet(QStringLiteral("#card { background: %1; border-radius: 12px; }").arg(Theme::field().name()));
        auto* cv = new QVBoxLayout(w);
        cv->setContentsMargins(16, 16, 16, 16);
        cv->setSpacing(12);
        cv->addWidget(text(title, 13, Theme::text(), 600));
        *inner = cv;
        return w;
    };
    auto row = [](const QString& name, const QString& value) {
        auto* r = new QWidget;
        auto* h = new QHBoxLayout(r);
        h->setContentsMargins(0, 0, 0, 0);
        h->setSpacing(8);
        h->addWidget(text(name, 12.5, Theme::textDim()));
        auto* val = text(value, 12.5, Theme::text());
        val->setTextInteractionFlags(Qt::TextSelectableByMouse);
        h->addWidget(val);
        h->addStretch(1);
        return r;
    };
    QVBoxLayout* inner;
    v->addWidget(card(QStringLiteral("Software Update"), &inner));
    inner->addWidget(row(QStringLiteral("Installed version"), QStringLiteral("%1 (%2)").arg(QCoreApplication::applicationVersion(), QStringLiteral("LX"))));
    auto lastText = [] {
        const auto last = Updates::shared().lastCheck();
        return last ? QLocale().toString(last->toLocalTime(), QLocale::ShortFormat) : QStringLiteral("Never");
    };
    auto* lastRow = row(QStringLiteral("Last checked"), lastText());
    inner->addWidget(lastRow);
    inner->addWidget(divider());
    // Automatic checks: off until turned on (nothing goes online unless asked); then once a day, at startup.
    auto* automatic = new QWidget;
    auto* ah = new QHBoxLayout(automatic);
    ah->setContentsMargins(0, 0, 0, 0);
    auto* sw = new Switch(Updates::shared().automatic(), [](bool on) { Updates::shared().setAutomatic(on); });
    ah->addWidget(sw);
    ah->addWidget(text(QStringLiteral("Check for updates automatically"), 12, Theme::text()));
    ah->addStretch(1);
    inner->addWidget(automatic);
    auto* check = new PillButton(QStringLiteral("Check for Updates…"));
    inner->addWidget(check, 0, Qt::AlignLeft);
    // As on the Mac, what the check finds is said in an alert; the button waits while it looks.
    connect(check, &QPushButton::clicked, this, [this, check] {
        check->setEnabled(false);
        Updates::shared().checkAndTell(this);
    });
    connect(&Updates::shared(), &Updates::checked, this, [check, lastRow, lastText](const Updates::Result&) {
        check->setEnabled(true);
        if (auto* l = lastRow->findChildren<QLabel*>().value(1)) l->setText(lastText());
    });
    v->addWidget(card(QStringLiteral("Release Notes"), &inner));
    inner->addWidget(text(QStringLiteral("Each update lists what's new before you install it. Every version's notes are on GitHub."), 12, Theme::textDim(), 400, true));
    auto* releases = new PillButton(QStringLiteral("View GitHub Releases"));
    connect(releases, &QPushButton::clicked, this, [] { QDesktopServices::openUrl(QUrl(Updates::releasesURL())); });
    inner->addWidget(releases, 0, Qt::AlignLeft);
    v->addStretch(1);
    return scrolled(content);
}

} // namespace er

namespace er {

/// The language what's said in clips is heard in (captions, cutting by what's said, search, AI apps): heard from the
/// speech itself by default, or one picked here. Languages the speech model can't hear are said, not guessed at.
QWidget* SettingsDialog::speechLanguageRow() {
    QLabel* detail = nullptr;
    auto* pick = new PillButton(QString());
    QWidget* row = settingsRow(QStringLiteral("Speech language"), &detail, pick);
    detail->setWordWrap(true);
    const auto languages = Transcripts::supportedLanguages();
    auto refresh = [pick, detail, languages] {
        const QString chosen = Transcripts::chosenLanguage();
        const QString code = chosen.section(u'_', 0, 0).section(u'-', 0, 0).toLower();
        QString label = QStringLiteral("Automatic");
        for (const auto& [c, name] : languages) if (c == code) label = name;
        if (!chosen.isEmpty() && label == QLatin1String("Automatic")) label = Transcripts::languageName(chosen);
        pick->setText(label + QStringLiteral("  ⌄"));
        QStringList lines;
        lines << (chosen.isEmpty() ? QStringLiteral("Automatic hears which language each clip is in.")
                                   : QStringLiteral("Captions and search hear speech in this language."));
        // This computer's other languages that can't be heard, so it's clear before captions are tried.
        QStringList unavailable;
        std::set<QString> seen;
        for (const QString& id : QLocale::system().uiLanguages()) {
            const QString c = id.section(u'-', 0, 0).section(u'_', 0, 0).toLower();
            bool known = false;
            for (const auto& l : languages) if (l.first == c) known = true;
            if (known || !seen.insert(c).second) continue;
            unavailable << Transcripts::languageName(c);
        }
        if (!unavailable.isEmpty()) lines << QStringLiteral("%1 can't be transcribed on this computer.").arg(unavailable.join(QStringLiteral(", ")));
        detail->setText(lines.join(u' '));
    };
    refresh();
    connect(pick, &QPushButton::clicked, this, [this, pick, languages, refresh] {
        QMenu menu(this);
        auto choose = [this, refresh](const QString& code) {
            if (code == Transcripts::chosenLanguage()) return;
            if (code.isEmpty()) QSettings().remove(QLatin1String(Transcripts::languageKey));
            else QSettings().setValue(QLatin1String(Transcripts::languageKey), code);
            refresh();
            c_.transcripts().languageChanged();
        };
        menu.addAction(QStringLiteral("Automatic"), this, [choose] { choose(QString()); });
        menu.addSeparator();
        for (const auto& [code, name] : languages) {
            const QString c = code;
            menu.addAction(name, this, [choose, c] { choose(c); });
        }
        menu.exec(pick->mapToGlobal(QPoint(0, pick->height())));
    });
    return row;
}

} // namespace er
