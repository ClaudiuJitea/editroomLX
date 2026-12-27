// VideoScopesPanel.swift: the video scopes, in a column beside the picture. Black in every theme, like the viewer.
#pragma once
#include "engine/VideoScopes.h"
#include <QWidget>

namespace er {

class VideoScopesPanel : public QWidget {
    Q_OBJECT
public:
    static constexpr int columnWidth = 240;
    explicit VideoScopesPanel(VideoScopes& scopes, QWidget* parent = nullptr);
    void setHdr(bool hdr);
    /// A scope's box, by place (0: Waveform, 1: RGB Parade, 2: Vectorscope).
    QRectF box(int i) const;
protected:
    void paintEvent(QPaintEvent*) override;
    bool event(QEvent* e) override;
private:
    void lines(QPainter& p, const QRectF& r, bool round) const;
    VideoScopes& scopes_;
    bool hdr_ = false;
};

} // namespace er
