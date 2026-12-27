// InspectorView.swift's building blocks: InspectorSection, ThinSlider, ParamRow (with ArrowSteps), CurveMenu,
// Chip, MenuField, FontPicker, ColorField, FrameSizeFields, CaptionEye and CaptionTextField. Sizes, colours,
// wording and behaviour are the Mac's; each widget can be refreshed with new values from the model without
// being rebuilt (so a drag in progress isn't interrupted).
#pragma once
#include "model/Captions.h"
#include "model/Types.h"
#include <QAbstractButton>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QWidget>
#include <QTimer>
#include <functional>
#include <optional>

class QVBoxLayout;
class QHBoxLayout;
class QLabel;
class QMenu;

namespace er {

class EditorModel;

/// A titled group of rows. Click the header to fold it away; the choice is remembered per section
/// ("inspector.collapsed.<title>").
class InspectorSection : public QWidget {
    Q_OBJECT
public:
    struct Action { QString title; std::function<void()> run; };
    InspectorSection(const QString& title, std::optional<Action> action = std::nullopt, bool collapsedByDefault = false,
                     bool marked = false, QWidget* parent = nullptr);
    QVBoxLayout* body() const { return body_; }
    void add(QWidget* w);
    void add(QLayout* l);
    bool collapsed() const { return collapsed_; }
    /// Beside the title (Grade's before/after eye); the rest of the header row still folds and unfolds.
    void setAccessory(QWidget* w);
    /// Right after the title, before the accessory (Voice Isolation's progress); shown and hidden as it likes.
    void setStatus(QWidget* w);
    /// Places the accessory again (after the status changed width or was shown or hidden).
    void placeAccessory();
    /// The ⋯ at the right of the header (SectionMenu: Copy, Paste, Reset, Remove), filled as it opens, and the trash
    /// beside it when the effect can be removed. Both show while the pointer is anywhere over the section.
    void setMenu(std::function<void(QMenu*)> fill, std::function<void()> remove = {});
protected:
    void enterEvent(QEnterEvent*) override { showActions(true); }
    void leaveEvent(QEvent*) override { showActions(false); }
private:
    void showActions(bool on);
    void toggle();
    void sync();
    QWidget* accessory_ = nullptr;
    QWidget* status_ = nullptr;
    QString title_;
    QWidget* header_;
    QWidget* content_;
    QVBoxLayout* body_;
    QAbstractButton* action_ = nullptr;
    /// The trash and the ⋯.
    QWidget* actions_ = nullptr;
    QHBoxLayout* top_ = nullptr;
    bool collapsed_;
    bool marked_;
    friend class SectionHeader;
};

/// A quiet 24 px glyph (the Inspector's +, a section's ⋯, the clip properties' ⋮) whose menu is filled as it opens;
/// hidden while there's nothing in it.
class GlyphMenuButton : public QAbstractButton {
    Q_OBJECT
public:
    enum class Glyph { plus, ellipsis, ellipsisVertical };
    /// Quieter, with nothing drawn behind it (a section's).
    bool plain = false;
    GlyphMenuButton(Glyph g, const QString& tip, std::function<void(QMenu*)> fill, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {24, 24}; }
    /// Whether opening it would show anything.
    bool hasItems() const;
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    Glyph glyph_;
    std::function<void(QMenu*)> fill_;
};

/// The trash in a section's header: Remove <section>, the same undoable edit as Remove Effect in its menu.
class TrashButton : public QAbstractButton {
    Q_OBJECT
public:
    TrashButton(const QString& title, std::function<void()> run, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {18, 16}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
};

/// A menu item that runs after the menu has closed (so a change that rebuilds the Inspector doesn't pull the menu
/// from under itself); disabled when there's nothing to run.
QAction* addMenuAction(QMenu* menu, const QString& title, std::function<void()> run);

/// A choice of a few, side by side in one field, the picked one raised (Segments: Green/Blue, Off/On).
class Segments : public QWidget {
    Q_OBJECT
public:
    Segments(const QStringList& options, int selected, std::function<void(int)> pick, QWidget* parent = nullptr);
    void setSelected(int i) { selected_ = i; update(); }
    QSize sizeHint() const override { return {150, 26}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
private:
    QStringList options_;
    int selected_;
    std::function<void(int)> pick_;
};

/// Slim slider: a 2 px track, filled in the text colour, and a 13 px knob. Normalised 0…1.
class ThinSlider : public QWidget {
    Q_OBJECT
public:
    explicit ThinSlider(QWidget* parent = nullptr);
    void setValue(double n) { value_ = n; update(); }
    std::function<void(bool)> onEditing;
    std::function<void(double)> onChange;
    QSize sizeHint() const override { return {120, 20}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void enterEvent(QEnterEvent*) override { hovering_ = true; update(); }
    void leaveEvent(QEvent*) override { hovering_ = false; update(); }
private:
    void drag(double x);
    double value_ = 0;
    bool dragging_ = false, hovering_ = false;
};

/// A number field: Return or leaving it applies what was typed, Esc puts the value back, ↑/↓ step it.
class NumberField : public QLineEdit {
    Q_OBJECT
public:
    explicit NumberField(QWidget* parent = nullptr);
    std::function<void(bool up, bool big)> onStep;
    std::function<void()> onCommit;
    std::function<void()> onCancel;
signals:
    void focusChanged(bool focused);
protected:
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
    void paintEvent(QPaintEvent*) override;
private:
    bool cancelled_ = false;
};

/// The row icon: an SF Symbol stand-in, or the fade in/out marks.
struct RowIcon {
    enum class Kind { symbol, fadeIn, fadeOut } kind = Kind::symbol;
    QString name;
    static RowIcon symbol(const QString& n) { return {Kind::symbol, n}; }
    static RowIcon fadeIn() { return {Kind::fadeIn, {}}; }
    static RowIcon fadeOut() { return {Kind::fadeOut, {}}; }
};

class RowIconView : public QWidget {
    Q_OBJECT
public:
    explicit RowIconView(RowIcon icon, QWidget* parent = nullptr);
    void setColor(const QColor& c) { color_ = c; update(); }
protected:
    void paintEvent(QPaintEvent*) override;
private:
    RowIcon icon_;
    QColor color_;
};

/// One parameter: icon, name, slider, typed value, and an optional trailing control (and one inside the
/// value field, on its right: the speed ramp and zoom buttons).
class ParamRow : public QWidget {
    Q_OBJECT
public:
    struct Spec {
        RowIcon icon;
        QString label;
        double value = 0, lo = 0, hi = 1;
        bool logarithmic = false;
        /// What ↑/↓ change it by (ten times with Shift); unset goes by what the field shows.
        std::optional<double> step;
        std::function<QString(double)> format;
        std::function<void(bool)> onEditing;
        std::function<void(double)> onChange;
        QWidget* trailing = nullptr;
        QWidget* inside = nullptr;
        /// Wider than usual for a long name (Saturation, Roughness: 66).
        int labelWidth = -1;
    };
    explicit ParamRow(Spec spec, QWidget* parent = nullptr);
    /// A new value from the model (the field keeps what's being typed in it).
    void setValue(double v);
private:
    double normalised() const;
    double denormalise(double n) const;
    void nudge(bool up, bool big);
    void commit();
    static std::optional<double> parse(const QString& s);
    Spec s_;
    ThinSlider* slider_;
    NumberField* field_;
};

/// The current fade shape as a small drawing; opens a menu of the shapes, each drawn beside its name.
class CurveMenu : public QAbstractButton {
    Q_OBJECT
public:
    CurveMenu(FadeCurve selection, bool rising, bool active, std::function<void(FadeCurve)> onPick, QWidget* parent = nullptr);
    void set(FadeCurve selection, bool active) { selection_ = selection; active_ = active; setToolTip(fadeCurveLabel(selection)); update(); }
    static QIcon glyph(FadeCurve c, bool rising, const QColor& color);
    QSize sizeHint() const override { return {48, 26}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    FadeCurve selection_;
    bool rising_, active_;
    std::function<void(FadeCurve)> onPick_;
};

/// A small toggle with a label ("Bold"): accent when on.
class Chip : public QAbstractButton {
    Q_OBJECT
public:
    Chip(const QString& label, bool active, std::function<void()> action, QWidget* parent = nullptr);
    void setActive(bool a) { active_ = a; update(); }
    QSize sizeHint() const override;
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    bool active_;
};

/// A field that opens a menu: the current choice and a chevron.
class MenuField : public QAbstractButton {
    Q_OBJECT
public:
    explicit MenuField(const QString& label, int height = 28, QWidget* parent = nullptr);
    QMenu* menu() const { return menu_; }
    void setLabel(const QString& l) { label_ = l; update(); }
    /// A symbol before the label, in the accent colour (the export sheet's Format menu).
    void setSymbol(const QString& s) { symbol_ = s; update(); }
    QSize sizeHint() const override { return {160, height_}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    QString label_;
    QString symbol_;
    int height_;
    QMenu* menu_;
};

/// Font family chooser: a field showing the current font that opens a searchable list, each name drawn in
/// its own face. Type to filter; Return picks the first match.
class FontPicker : public QAbstractButton {
    Q_OBJECT
public:
    FontPicker(const QString& selection, std::function<void(const QString&)> onPick, QWidget* parent = nullptr);
    void setSelection(const QString& s) { selection_ = s; update(); }
    QSize sizeHint() const override { return {160, 28}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    void open();
    QString selection_;
    std::function<void(const QString&)> onPick_;
};

/// A colour well: shows the colour, opens the colour picker (changes apply as they're picked).
class ColorField : public QAbstractButton {
    Q_OBJECT
public:
    ColorField(RGBA color, std::function<void(RGBA)> onChange, QWidget* parent = nullptr);
    void setColor(RGBA c) { color_ = c; update(); }
    QSize sizeHint() const override { return {44, 24}; }
protected:
    void paintEvent(QPaintEvent*) override;
private:
    RGBA color_;
    std::function<void(RGBA)> onChange_;
};

/// Width × height entry for a custom sequence size. Return or clicking away applies, Esc reverts, ↑/↓ two
/// pixels (twenty with Shift), since sizes are kept even.
class FrameSizeFields : public QWidget {
    Q_OBJECT
public:
    FrameSizeFields(int width, int height, std::function<void(int, int)> apply, QWidget* parent = nullptr);
    void set(int width, int height);
private:
    void sync();
    void commit();
    int width_, height_;
    std::function<void(int, int)> apply_;
    NumberField* w_;
    NumberField* h_;
};

/// Shows or hides part of the captions' look: a bare eye, a little brighter on hover.
/// Beside Grade's title: the grade on or off (off, it's kept but not shown or exported). Only there when there's a
/// grade.
class GradeEye : public QAbstractButton {
    Q_OBJECT
public:
    GradeEye(bool hidden, std::function<void()> action, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {18, 16}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    bool hidden_;
};

/// While a file's sound is being split for Voice Isolation: a small spinner and how far along (InspectorView's
/// EnhanceStatus). `progress` gives the files' average (nullopt: none is being made), asked again on `refresh()`.
class EnhanceStatus : public QWidget {
    Q_OBJECT
public:
    explicit EnhanceStatus(std::function<std::optional<double>()> progress, QWidget* parent = nullptr);
    QSize sizeHint() const override;
    void refresh();
protected:
    void paintEvent(QPaintEvent*) override;
private:
    std::function<std::optional<double>()> progress_;
    std::optional<double> shown_;
    QTimer* spin_;
    int angle_ = 0;
};

class CaptionEye : public QAbstractButton {
    Q_OBJECT
public:
    CaptionEye(bool on, std::function<void()> action, QWidget* parent = nullptr);
    QSize sizeHint() const override { return {18, 16}; }
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    bool on_;
};

/// A caption's words, retyped in place: set on Return or when the field is left; Escape puts them back.
/// Double-clicking a caption on the timeline puts the cursor here.
class CaptionTextField : public QPlainTextEdit {
    Q_OBJECT
public:
    CaptionTextField(EditorModel& m, CaptionBlock block, QWidget* parent = nullptr);
    void setBlock(const CaptionBlock& b);
    void takeRequest();
protected:
    void keyPressEvent(QKeyEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
private:
    void commit();
    void fit();
    EditorModel& m_;
    CaptionBlock block_;
    std::optional<CaptionBlock> editing_;
    bool cancelled_ = false;
    bool settingText_ = false;
};

/// The row a colour, eye or other control sits in: icon, name, then the controls on the right.
/// `afterLabel` sits right after the name (the caption highlight and outline eyes, as Grade's beside its title).
QWidget* labelledRow(const RowIcon& icon, const QString& label, std::initializer_list<QWidget*> right, bool dim = false,
                     int labelWidth = -1, QWidget* afterLabel = nullptr);
/// Small faint note text under a row (10–10.5 px).
QLabel* note(const QString& text, double px = 10.5, int indent = 0);

/// The width of the row names' column.
int rowLabelWidth();
/// A number to a tenth ("12.5"), whole numbers without the ".0" ("12").
QString tenths(double v);
/// A percentage to a tenth ("95.3%"), whole numbers without the ".0" ("100%").
inline QString percentTenths(double v) { return tenths(v) + u'%'; }

} // namespace er
