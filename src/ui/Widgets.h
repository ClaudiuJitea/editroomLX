// Small shared widgets: pill buttons, toggle chips, hairlines, section headers.
#pragma once
#include <QAbstractButton>
#include <QLabel>
#include <QPushButton>
#include <QWidget>

namespace er {

/// The Mac's PillButton: rounded, quiet or prominent (white with dark type).
class PillButton : public QPushButton {
    Q_OBJECT
public:
    PillButton(const QString& title, bool prominent = false, QWidget* parent = nullptr);
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { hover_ = true; update(); }
    void leaveEvent(QEvent*) override { hover_ = false; update(); }
private:
    bool prominent_;
    bool hover_ = false;
};

/// A text toggle in a toolbar ("Snap", "Sticky"…): dim when off, bright when on.
class ToggleChip : public QPushButton {
    Q_OBJECT
public:
    explicit ToggleChip(const QString& title, QWidget* parent = nullptr);
protected:
    void paintEvent(QPaintEvent*) override;
};

/// The Mac's IconButton (Theme.swift): a symbol in a square, dim until hovered, a rounded hover fill.
class IconButton : public QAbstractButton {
    Q_OBJECT
public:
    IconButton(const QString& symbol, int size = 28, const QString& help = QString(), QWidget* parent = nullptr);
    void setSymbol(const QString& s) { symbol_ = s; update(); }
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    QString symbol_;
    int size_;
};

/// A one-pixel line in the stroke colour.
class Hairline : public QWidget {
public:
    explicit Hairline(Qt::Orientation o, QWidget* parent = nullptr);
protected:
    void paintEvent(QPaintEvent*) override;
};

/// "VIDEO FADE": small caps section label.
QLabel* sectionLabel(const QString& text);

} // namespace er
