// MagicPopover.swift: the Magic button's panel. One chip picks the AI (Claude, ChatGPT, Gemini or Local, as shown in
// Settings › Magic) and its model, another how hard it thinks; what to make or change; Make; while it works, who's
// doing what and Stop; then what the AI said.
#pragma once
#include "MagicAgent.h"
#include <QDialog>
#include <functional>

class QLabel;
class QPlainTextEdit;
class QPushButton;

namespace er {

class MenuField;

class MagicPopover : public QDialog {
    Q_OBJECT
public:
    MagicPopover(Controller& c, MagicAgent& agent, QWidget* parent = nullptr);
    /// Opens Settings › Magic (Add Model…, when Local is the only one); set by the app.
    static std::function<void()>& openMagicSettings();
private:
    void refresh();
    void fillAIMenu();
    void fillEffortMenu();
    QString tab() const;
    Controller& c_;
    MagicAgent& agent_;
    QPlainTextEdit* request_;
    QLabel* status_;
    QLabel* note_;
    QPushButton* go_;
    MenuField* ai_;
    MenuField* effort_;
    /// Where to get the AI picked, when it isn't on this computer (the panel says so instead).
    QString missingURL_;
    QLabel* missing_;
};

} // namespace er
