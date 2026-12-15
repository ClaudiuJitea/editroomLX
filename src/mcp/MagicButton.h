// ContentView.swift's MagicButton: starts the magic edit. While Magic works the button names who is working (Claude,
// ChatGPT, Gemini, or Local for Editroom's own cut) with a spinner, and what it's doing shows beside it ("Reading",
// "Analyzing 3 of 5", "Editing"); hovering offers Stop in the same space. Otherwise a click opens the Magic panel.
// When a run finishes, what was said shows in a note under the button (MagicNoteView), or an alert says why it failed.
#pragma once
#include "MagicAgent.h"
#include <QAbstractButton>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

class QLabel;

namespace er {

class MagicButton : public QAbstractButton {
    Q_OBJECT
public:
    MagicButton(MagicAgent& agent, QWidget* parent = nullptr);
    /// The tab in front's editor (whose Local runs and media it follows).
    void setController(Controller& c);
    /// Anything Magic is doing that Stop (or Esc) can stop.
    bool working() const;
    /// Who's working, for the button: the AI, or Local; empty when nothing is.
    QString worker() const;
    /// What Magic is doing, shown beside the button.
    QString status() const;
    /// The status line beside the button (made by the button; placed before it by whoever lays it out).
    QLabel* statusLabel() const { return status_; }
    QSize sizeHint() const override;
    /// Shows a finished run's note under the button (for tests and the app's own runs alike).
    void showNote(std::optional<MagicAgent::Kind> who, const QString& said, bool changed, const QString& detail);
signals:
    /// Clicked with nothing running: the Magic panel should open.
    void openRequested();
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    void refresh();
    bool hasMedia() const;
    MagicAgent& agent_;
    Controller* c_ = nullptr;
    QLabel* status_;
    QTimer tick_;
    QElapsedTimer localStarted_;
    QList<QMetaObject::Connection> links_;
    double spin_ = 0;
    bool wasBusy_ = false;
};

} // namespace er
