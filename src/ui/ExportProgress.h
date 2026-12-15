// ExportProgress.swift: the title strip's pill for exports running in the background: progress and time left, or the
// result (Exported, Export failed, Cancelled), with how many more are waiting. Click it for the list (newest first),
// to cancel one or show a finished file, or to clear the finished ones.
#pragma once
#include "engine/Exporter.h"
#include <QAbstractButton>
#include <QFrame>
#include <QPointer>

namespace er {

class ExportList;

class ExportProgressPill : public QAbstractButton {
    Q_OBJECT
public:
    explicit ExportProgressPill(ExportQueue& queue, QWidget* parent = nullptr);
    QSize sizeHint() const override;
    /// What the pill says: "42%  ·  0:31 left", "Exported", "Export failed" or "Cancelled".
    QString status() const;
    /// The list under the pill, while it's open.
    ExportList* list() const { return list_; }
    /// "H.264 · 1080p · 42%", "WAV · −14.0 LUFS", "FCPXML · waiting", or why it failed.
    static QString detail(const ExportQueue& queue, const ExportQueue::Item& item);
protected:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    void refresh();
    void openList();
    ExportQueue& queue_;
    QPointer<ExportList> list_;
};

/// The list under the pill (ExportList): a row per export, newest first.
class ExportList : public QFrame {
    Q_OBJECT
public:
    ExportList(ExportQueue& queue, QWidget* parent = nullptr);
protected:
    void hideEvent(QHideEvent*) override;
private:
    void rebuild();
    ExportQueue& queue_;
};

} // namespace er
