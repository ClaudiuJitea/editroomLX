#include "MagicPopover.h"
#include "LocalMagic.h"
#include "MentionField.h"
#include "ui/Theme.h"
#include "ui/InspectorWidgets.h"
#include "ui/Widgets.h"
#include <QMenu>
#include <QDesktopServices>
#include <QUrl>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSettings>
#include <QVBoxLayout>

namespace er {

std::function<void()>& MagicPopover::openMagicSettings() {
    static std::function<void()> f;
    return f;
}

namespace {
QString effortLabel(const QString& e) {
    if (e == QLatin1String("xhigh")) return QStringLiteral("Extra high");
    if (e.isEmpty()) return e;
    return e.left(1).toUpper() + e.mid(1);
}
} // namespace

MagicPopover::MagicPopover(Controller& c, MagicAgent& agent, QWidget* parent) : QDialog(parent), c_(c), agent_(agent) {
    setWindowTitle(QStringLiteral("Magic"));
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(18, 16, 18, 16);
    missing_ = new QLabel;
    missing_->setWordWrap(true);
    missing_->setAlignment(Qt::AlignCenter);
    missing_->setTextFormat(Qt::RichText);
    missing_->setMinimumHeight(90);
    v->addWidget(missing_);
    request_ = new MentionField(c_.model());
    request_->setFixedHeight(90);
    v->addWidget(request_);
    status_ = new QLabel;
    status_->setFont(Theme::font(11.5, 500));
    v->addWidget(status_);
    note_ = new QLabel;
    note_->setWordWrap(true);
    note_->setFont(Theme::font(11.5));
    v->addWidget(note_);
    // The bottom row: the AI and its model, how hard it thinks, then Make.
    auto* foot = new QHBoxLayout;
    ai_ = new MenuField(QString(), 28);
    ai_->setMinimumWidth(170);
    ai_->setToolTip(QStringLiteral("Which AI and model makes the edit"));
    effort_ = new MenuField(QString(), 28);
    effort_->setMinimumWidth(110);
    connect(ai_->menu(), &QMenu::aboutToShow, this, &MagicPopover::fillAIMenu);
    connect(effort_->menu(), &QMenu::aboutToShow, this, &MagicPopover::fillEffortMenu);
    foot->addWidget(ai_);
    foot->addWidget(effort_);
    foot->addStretch();
    go_ = new PillButton(QStringLiteral("Make"), true);
    foot->addWidget(go_);
    v->addLayout(foot);
    setMinimumWidth(460);
    connect(static_cast<MentionField*>(request_), &MentionField::submitted, go_, &QPushButton::click);
    connect(go_, &QPushButton::clicked, this, [this] {
        if (!missingURL_.isEmpty()) { QDesktopServices::openUrl(QUrl(missingURL_)); return; }
        if (agent_.running()) { agent_.stop(); return; }
        note_->clear();
        const QString t = tab();
        if (t == QLatin1String("local")) {
            LocalMagic& local = LocalMagic::of(c_);
            if (local.busy()) { local.stop(); refresh(); return; }
            c_.model().addMagicPrompt(request_->toPlainText(), t);
            local.run(request_->toPlainText());
            refresh();
            return;
        }
        c_.model().addMagicPrompt(request_->toPlainText(), t);
        agent_.start(request_->toPlainText(), MagicAgent::kind(t).value_or(MagicAgent::Kind::claude));
        refresh();
    });
    connect(&agent_, &MagicAgent::statusChanged, this, &MagicPopover::refresh);
    connect(&LocalMagic::of(c_), &LocalMagic::statusChanged, this, &MagicPopover::refresh);
    connect(&LocalMagic::of(c_), &LocalMagic::finished, this, [this](const QString& said, bool) {
        note_->setText(said);
        refresh();
    });
    connect(&agent_, &MagicAgent::finished, this, [this](const QString& said, bool changed, const QString& failure) {
        const auto k = MagicAgent::kind(tab());
        const QString who = k ? MagicAgent::name(*k) : QStringLiteral("Magic");
        note_->setText(failure.isEmpty() ? said : QStringLiteral("%1 couldn't make the edit. %2").arg(who, failure));
        (void)changed;
        refresh();
    });
    refresh();
}

QString MagicPopover::tab() const {
    const QStringList shown = MagicAgent::shownTabs();
    const QString saved = QSettings().value(QStringLiteral("magicTab")).toString();
    return shown.contains(saved) ? saved : shown.front();
}

/// A row per AI (its models in a submenu); with only one AI, its models straight away. Add Model… when Local is the
/// only one, opening Settings › Magic.
void MagicPopover::fillAIMenu() {
    QMenu* menu = ai_->menu();
    menu->clear();
    const QStringList shown = MagicAgent::shownTabs();
    const QString current = tab();
    auto addModels = [this, current](QMenu* into, const QString& raw) {
        const auto k = MagicAgent::kind(raw);
        if (!k) return;
        const QString picked = agent_.model(*k);
        for (const auto& o : agent_.models(*k)) {
            QAction* a = into->addAction(o.name);
            a->setCheckable(true);
            a->setChecked(raw == current && o.id == picked);
            const QString id = o.id, eff = o.defaultEffort;
            const auto kk = *k;
            connect(a, &QAction::triggered, this, [this, raw, kk, id, eff] {
                QSettings().setValue(QStringLiteral("magicTab"), raw);
                // A new model starts at its usual effort, unless the one set before is one it has.
                QString e = agent_.effort(kk);
                bool has = false;
                for (const auto& m : agent_.models(kk)) if (m.id == id) has = m.efforts.contains(e);
                agent_.setModel(kk, id, has ? e : eff);
                refresh();
            });
        }
    };
    if (shown.size() == 1) {
        if (shown.front() == QLatin1String("local")) {
            QAction* l = menu->addAction(QStringLiteral("Local"));
            l->setCheckable(true);
            l->setChecked(true);
            menu->addSeparator();
            menu->addAction(QStringLiteral("Add Model…"), this, [this] { close(); if (openMagicSettings()) openMagicSettings()(); });
        } else {
            addModels(menu, shown.front());
        }
        return;
    }
    for (const QString& raw : shown) {
        if (raw == QLatin1String("local")) {
            QAction* l = menu->addAction(QStringLiteral("Local"));
            l->setCheckable(true);
            l->setChecked(current == raw);
            connect(l, &QAction::triggered, this, [this] { QSettings().setValue(QStringLiteral("magicTab"), QStringLiteral("local")); refresh(); });
            continue;
        }
        const auto k = MagicAgent::kind(raw);
        QMenu* sub = menu->addMenu(MagicAgent::name(*k));
        addModels(sub, raw);
    }
}

void MagicPopover::fillEffortMenu() {
    QMenu* menu = effort_->menu();
    menu->clear();
    const auto k = MagicAgent::kind(tab());
    if (!k) return;
    const QString m = agent_.model(*k), cur = agent_.effort(*k);
    for (const auto& o : agent_.models(*k)) {
        if (o.id != m) continue;
        for (const QString& e : o.efforts) {
            QAction* a = menu->addAction(effortLabel(e));
            a->setCheckable(true);
            a->setChecked(e == cur);
            const auto kk = *k;
            connect(a, &QAction::triggered, this, [this, kk, m, e] { agent_.setModel(kk, m, e); refresh(); });
        }
    }
}

void MagicPopover::refresh() {
    const bool empty = c_.model().project().clips.empty();
    const QString t = tab();
    const auto k = MagicAgent::kind(t);
    const QString name = k ? MagicAgent::name(*k) : QStringLiteral("Local");
    // The chip: the AI and its model ("Claude · Opus 5.5"), or Local.
    QString chip = name;
    if (k) {
        const QString m = agent_.model(*k);
        for (const auto& o : agent_.models(*k)) if (o.id == m) chip += QStringLiteral(" · ") + o.name;
        effort_->setLabel(effortLabel(agent_.effort(*k)));
    }
    ai_->setLabel(chip);
    effort_->setVisible(k.has_value() && !agent_.effort(*k).isEmpty());
    if (!k)
        request_->setPlaceholderText(empty ? QStringLiteral("Describe the video you want (length, pace, look, music, vertical), or leave this empty for the best cut.")
                                           : QStringLiteral("Describe what to change (length, pace, look, music, vertical), or leave this empty to improve the edit."));
    else
        request_->setPlaceholderText(empty ? QStringLiteral("Describe the video you want, or leave this empty and %1 will make the best video it can from the clips and music in your Media.").arg(name)
                                           : QStringLiteral("Describe what to change, or leave this empty and %1 will make the best video it can from your Media.").arg(name));
    const LocalMagic& local = LocalMagic::of(c_);
    status_->setText(!k ? local.status() : agent_.status());
    go_->setText((!k ? local.busy() : agent_.running()) ? QStringLiteral("Stop") : QStringLiteral("Make"));
    // Not on this computer: what it goes through, and where to get it.
    missingURL_.clear();
    if (k && MagicAgent::cli(*k).isEmpty() && !agent_.running()) {
        QString title, text, button;
        switch (*k) {
        case MagicAgent::Kind::claude:
            title = QStringLiteral("Get Claude Code");
            text = QStringLiteral("Claude edits for you through Claude Code on this computer. Install it, then come back to connect.");
            button = QStringLiteral("Download Claude Code");
            missingURL_ = QStringLiteral("https://claude.com/claude-code");
            break;
        case MagicAgent::Kind::chatgpt:
            title = QStringLiteral("Get Codex");
            text = QStringLiteral("ChatGPT edits for you through Codex on this computer. Install it, then come back to connect.");
            button = QStringLiteral("Download Codex");
            missingURL_ = QStringLiteral("https://developers.openai.com/codex/cli");
            break;
        case MagicAgent::Kind::gemini:
            // Magic runs Antigravity's CLI, a separate install from Google.
            title = button = QStringLiteral("Get the Antigravity CLI");
            text = QStringLiteral("Magic runs Gemini with Antigravity's command-line agent and your Antigravity sign-in. Install it once, then come back.");
            missingURL_ = QStringLiteral("https://antigravity.google/product/antigravity-cli");
            break;
        }
        const QString plan = *k == MagicAgent::Kind::gemini ? QStringLiteral("Google") : MagicAgent::name(*k);
        missing_->setText(QStringLiteral("<div style='color:%1;font-size:11px'>Uses your %2 plan</div><div style='font-size:14px;font-weight:600'>%3</div>"
                                         "<div style='color:%1'>%4</div>").arg(Theme::textDim().name(), plan, title.toHtmlEscaped(), text.toHtmlEscaped()));
        go_->setText(button);
    }
    missing_->setVisible(!missingURL_.isEmpty());
    request_->setVisible(missingURL_.isEmpty());
    status_->setVisible(missingURL_.isEmpty());
    effort_->setVisible(k.has_value() && !agent_.effort(*k).isEmpty() && missingURL_.isEmpty());
    ai_->setEnabled(!agent_.running() && !local.busy());
}

} // namespace er
