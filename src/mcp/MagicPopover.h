// MagicPopover.swift: the Magic button's panel. The chip under the prompt picks Claude, ChatGPT, Gemini or Local (as
// Settings › Magic shows them) and the model; another how hard it thinks. An AI that's ready shows the prompt: what
// should change (or what to make), with Ideas to fill it and the History of prompts sent; one that isn't walks through
// getting or connecting it right here. Make it closes the panel and starts the run, which the Magic button follows.
//
// MagicNoteView: what the AI (or Local) said when it finished, with Undo when it changed the timeline, and Done.
#pragma once
#include "MagicAgent.h"
#include <QFrame>
#include <functional>

class QLabel;
class QVBoxLayout;

namespace er {

class MentionField;

class MagicPopover : public QFrame {
    Q_OBJECT
public:
    MagicPopover(Controller& c, MagicAgent& agent, QWidget* parent = nullptr);
    /// Opens Settings › Magic (Add Model…, when Local is the only one); set by the app.
    static std::function<void()>& openMagicSettings();
    /// Opens under `anchor` (the Magic button), its middle under the button's.
    void popUp(QWidget* anchor);
    /// The tab the panel is on: "claude", "chatgpt", "gemini" or "local".
    QString tab() const;
    /// The ideas for a tab: sections ("Improve", "Create", "Sound") of a name, an icon and the prompt each fills in.
    struct Idea { QString name, symbol, prompt; };
    static std::vector<std::pair<QString, std::vector<Idea>>> ideas(bool local, bool hasEdit);
    /// History's prompts at most two lines of about `width` characters, broken between words, with … if there's more.
    static QString wrapped(const QString& text, int width = 34);
    /// ↑ in an empty box brings back the last prompt, each ↑ the one before; ↓ comes forward again, to an empty box.
    /// The text to show, or nothing when the key isn't for history.
    static std::optional<QString> recalled(const std::vector<MagicHistoryEntry>& history, const QString& now, bool back);
    MentionField* box() const { return box_; }
    /// Make it: the panel closes and the run starts.
    void go();
private:
    void build();
    QWidget* aiChip();
    QWidget* effortChip(MagicAgent::Kind k);
    QWidget* planNote(const QString& text);
    QWidget* promptForm(std::optional<MagicAgent::Kind> k);
    QWidget* centered(MagicAgent::Kind k, const QString& title, const QString& text, QWidget* buttons, const QString& failure = QString());
    void openIdeas(QWidget* from);
    void openHistory(QWidget* from);
    Controller& c_;
    MagicAgent& agent_;
    QVBoxLayout* root_;
    QWidget* content_ = nullptr;
    MentionField* box_ = nullptr;
    QString connectFailure_;
};

/// What the AI said when it finished (MagicNoteView): who made it and how long it took, what it said (links can be
/// clicked), Undo when the timeline changed, and Done. Space plays and pauses meanwhile; Esc and Return close it.
class MagicNote : public QFrame {
    Q_OBJECT
public:
    /// `agent`: who made it, or none for Local; `detail`: "Opus 5.5 · Low · 54s" or "On this computer · 3s".
    MagicNote(Controller& c, std::optional<MagicAgent::Kind> agent, const QString& text, bool changed, const QString& detail, QWidget* parent = nullptr);
    void popUp(QWidget* anchor);
protected:
    void keyPressEvent(QKeyEvent* e) override;
private:
    Controller& c_;
};

} // namespace er
