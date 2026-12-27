// TabStrip.swift: the open projects, as tabs across the title strip, each as wide as its name (up to a limit), with +
// for a new one. Only the tab in front has a pill; the others are just their names until hovered. With more than fit,
// they shrink evenly and their names are cut short, and the rest go in a "6 more tabs ⌄" menu. One project shows just
// its name (with × on hover to close it, unless it's already empty). Dragged by its name, a tab changes place.
#pragma once
#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>
#include <map>
#include <optional>
#include <vector>

namespace er {

class Workspace;
class ShortcutStore;

class TabStrip : public QWidget {
    Q_OBJECT
public:
    TabStrip(Workspace& w, ShortcutStore& keys, QWidget* parent = nullptr);
    /// Narrower than this, tabs are put in the "more tabs" menu instead.
    static constexpr double minTab = 84, maxTab = 190, spacing = 2, plusWidth = 26, moreWidth = 124;
    QSize sizeHint() const override { return {600, 28}; }
    QSize minimumSizeHint() const override { return {160, 28}; }

    /// Where each shown tab is (for tests): its index in the workspace and its box.
    struct Item { int index; QRectF box; QRectF close; bool closable; };
    std::vector<Item> items() const;
    QRectF plusBox() const;
    QRectF moreBox() const;
    int hiddenCount() const;

    /// Preview the gap as the dragged edge crosses each neighbor's midpoint. Keep the
    /// layout and project order unchanged until release, even when tab widths differ.
    struct TabDrag {
        QString source, target;
        std::map<QString, double> offsets;
        static std::optional<TabDrag> make(const QString& source, double dx, const std::map<QString, QRectF>& frames);
    };
    /// The drag under way (for tests).
    const std::optional<TabDrag>& dragging() const { return drag_; }

protected:
    void paintEvent(QPaintEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void leaveEvent(QEvent*) override;
    void contextMenuEvent(QContextMenuEvent*) override;
    bool event(QEvent*) override;

private:
    struct Layout { std::vector<Item> items; QRectF plus, more; std::vector<int> hidden; };
    Layout layout() const;
    double idealWidth(int i, bool closable) const;
    /// Where a tab is drawn from its place now: with the pointer, or eased out of the way.
    double offset(const QString& slot) const;
    void setDrag(std::optional<TabDrag> d);
    Workspace& w_;
    ShortcutStore& keys_;
    QPointF mouse_{-1, -1};
    bool pressedClose_ = false;
    /// The tab pressed (its slot), where, and whether by its name (which drags it).
    QString pressed_;
    bool pressing_ = false, onLabel_ = false, moved_ = false;
    QPointF pressAt_;
    std::optional<TabDrag> drag_;
    /// The neighbours' offsets as the gap last moved, eased from there over 0.13 s.
    std::map<QString, double> from_;
    QElapsedTimer eased_;
    QTimer ease_;
};

} // namespace er
