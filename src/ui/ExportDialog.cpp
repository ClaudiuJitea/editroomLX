#include "ExportDialog.h"
#include "Alert.h"
#include "InspectorWidgets.h"
#include "Symbols.h"
#include "Theme.h"
#include "Widgets.h"
#include "engine/FCPXMLExporter.h"
#include "engine/PlaybackEngine.h"
#include "model/Timecode.h"
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QSettings>
#include <QStandardPaths>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace er {

namespace {

QColor sheetLabel() { return Theme::hex(Theme::p().sheetLabel); }

/// "~/Movies/Exports": the home folder as ~.
QString tildePath(const QString& path) {
    const QString home = QDir::homePath();
    if (path == home) return QStringLiteral("~");
    if (path.startsWith(home + u'/')) return u'~' + path.mid(home.size());
    return path;
}

/// The Location field (FolderButton): the folder, cut from the front when it's long, and a folder icon.
class FolderButton : public QAbstractButton {
public:
    FolderButton(QWidget* parent = nullptr) : QAbstractButton(parent) {
        setFixedHeight(ExportDialog::fieldHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        setToolTip(QStringLiteral("Choose where exports are saved"));
        setObjectName(QStringLiteral("exportFolder"));
    }
    void setFolder(const QString& f) { folder_ = f; setText(f); update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hover = underMouse();
        p.setBrush(hover ? Theme::hover() : Theme::field());
        p.setPen(QPen(Theme::ink(0.05), 1));
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 8, 8);
        p.setFont(Theme::font(11.5, 500));
        p.setPen(Theme::text());
        const QRectF tr(11, 0, width() - 11 - 11 - 12 - 8, height());
        p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, QFontMetrics(p.font()).elidedText(tildePath(folder_), Qt::ElideLeft, int(tr.width())));
        Symbols::draw(p, QStringLiteral("folder"), QPointF(width() - 11 - 6, height() / 2.0), 12, hover ? Theme::text() : sheetLabel());
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { update(); }
private:
    QString folder_;
};

/// A small grey line with an icon under the preview ("1920 × 1080", "30 fps", "~18 MB").
QWidget* stat(const QString& symbol, const QString& text) {
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(6);
    if (!symbol.isEmpty()) {
        auto* icon = new QLabel;
        icon->setPixmap(Symbols::icon(symbol, 11.5, sheetLabel()).pixmap(16, 16));
        h->addWidget(icon);
    }
    auto* l = new QLabel(text);
    l->setFont(Theme::font(11.5));
    l->setStyleSheet(QStringLiteral("color: %1;").arg(sheetLabel().name()));
    h->addWidget(l);
    return w;
}

QWidget* statDivider() {
    auto* d = new QWidget;
    d->setFixedSize(1, 13);
    d->setAttribute(Qt::WA_StyledBackground);
    d->setStyleSheet(QStringLiteral("background: %1;").arg(Theme::ink(0.14).name(QColor::HexArgb)));
    return d;
}

} // namespace

// MARK: - The preview box

/// The preview (PreviewPlayerBox): black, the picture fitted in it, a play button in the middle while paused or under
/// the mouse, a scrub bar along the bottom while playing or under the mouse. For an export that crops to another
/// shape, what it leaves out is dimmed: drag the bright window to choose what to keep. A WAV shows a waveform.
class ExportPreviewBox : public QWidget {
public:
    ExportPreviewBox(ExportPreviewPlayer& player, QWidget* parent = nullptr) : QWidget(parent), player_(player) {
        setFixedSize(ExportDialog::previewWidth, int(std::round(ExportDialog::previewWidth * 9.0 / 16)));
        setMouseTracking(true);
        setToolTip(QStringLiteral("Play preview"));
        setObjectName(QStringLiteral("exportPreview"));
        connect(&player_, &ExportPreviewPlayer::changed, this, qOverload<>(&QWidget::update));
    }
    bool showsVideo = true;
    double projectAspect = 16.0 / 9;
    /// The output size when it crops the picture; none shows the whole frame.
    std::optional<QSizeF> crop;
    double* reframeX = nullptr;
    double* reframeY = nullptr;
    /// "Upscaled from 1080p", over the top-left corner; empty for none.
    QString upscaled;

    /// Where the picture sits in the box, and the window of it the export keeps.
    std::pair<QRectF, QRectF> geometry() const {
        const QSizeF box = size();
        const double pw = std::min(box.width(), box.height() * projectAspect);
        const QRectF picture((box.width() - pw) / 2, (box.height() - pw / projectAspect) / 2, pw, pw / projectAspect);
        if (!crop) return {picture, picture};
        const double oa = crop->width() / crop->height();
        const QSizeF s = oa < projectAspect ? QSizeF(picture.height() * oa, picture.height()) : QSizeF(picture.width(), picture.width() / oa);
        const double rx = reframeX ? *reframeX : 0.5, ry = reframeY ? *reframeY : 0.5;
        const double cx = std::min(std::max(picture.left() + s.width() / 2, picture.left() + rx * picture.width()), picture.right() - s.width() / 2);
        const double cy = std::min(std::max(picture.top() + s.height() / 2, picture.top() + ry * picture.height()), picture.bottom() - s.height() / 2);
        return {picture, QRectF(cx - s.width() / 2, cy - s.height() / 2, s.width(), s.height())};
    }

protected:
    QRectF scrubRect() const { return QRectF(10, height() - 6 - 22, width() - 20, 22); }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        QPainterPath shape;
        shape.addRoundedRect(QRectF(rect()), 9, 9);
        p.setClipPath(shape);
        p.fillRect(rect(), Qt::black);
        const auto [picture, window] = geometry();
        if (showsVideo) {
            const QImage& f = player_.frame();
            if (!f.isNull()) p.drawImage(picture, f);
            if (crop) {
                QPainterPath dim;
                dim.addRect(QRectF(rect()));
                dim.addRect(window);
                dim.setFillRule(Qt::OddEvenFill);
                p.fillPath(dim, QColor(0, 0, 0, int(0.6 * 255)));
                p.setPen(QPen(QColor(255, 255, 255, int(0.9 * 255)), 1.5));
                p.setBrush(Qt::NoBrush);
                p.drawRect(window.adjusted(0.75, 0.75, -0.75, -0.75));
            }
        } else {
            Symbols::draw(p, QStringLiteral("waveform"), QPointF(width() / 2.0, height() / 2.0), 30, Theme::textFaint(), 300);
        }
        const bool hovering = underMouse();
        // The scrub bar along the bottom while playing or under the mouse: drag it to move through.
        if (player_.isPlaying() || hovering) {
            QLinearGradient g(0, height() - 34, 0, height());
            g.setColorAt(0, QColor(0, 0, 0, 0));
            g.setColorAt(1, QColor(0, 0, 0, int(0.55 * 255)));
            p.fillRect(QRectF(0, height() - 34, width(), 34), g);
            const QRectF bar = scrubRect();
            const bool hot = scrubbing_ || bar.contains(lastMouse_);
            const double th = hot ? 4 : 3;
            const double x = bar.width() * player_.progress();
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 255, 255, int(0.25 * 255)));
            p.drawRoundedRect(QRectF(bar.left(), bar.center().y() - th / 2, bar.width(), th), th / 2, th / 2);
            p.setBrush(Qt::white);
            p.drawRoundedRect(QRectF(bar.left(), bar.center().y() - th / 2, std::max(0.0, x), th), th / 2, th / 2);
            const double kh = hot ? 12 : 9;
            p.setBrush(Theme::accent());
            p.drawRoundedRect(QRectF(bar.left() + x - 1, bar.center().y() - kh / 2, 2, kh), 1, 1);
        }
        if (!player_.isPlaying() || hovering) {
            const double s = hovering ? 26 * 1.08 : 26;
            Symbols::draw(p, player_.isPlaying() ? QStringLiteral("pause.fill") : QStringLiteral("play.fill"), QPointF(width() / 2.0, height() / 2.0), s, Qt::white, 700);
        }
        if (!upscaled.isEmpty()) {
            // Exported bigger than the sequence: said so, since it's upscaled (sharpened as it's enlarged), not stretched.
            p.setFont(Theme::font(11, 500));
            const int tw = QFontMetrics(p.font()).horizontalAdvance(upscaled);
            const QRectF badge(8, 8, 7 + 10 + 5 + tw + 7, 20);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, int(0.55 * 255)));
            p.drawRoundedRect(badge, 5, 5);
            Symbols::draw(p, QStringLiteral("arrow.up.left.and.arrow.down.right"), QPointF(badge.left() + 7 + 5, badge.center().y()), 9.5, Theme::hex(0xF2F2F0), 600);
            p.setPen(Theme::hex(0xF2F2F0));
            p.drawText(QRectF(badge.left() + 7 + 10 + 5, badge.top(), tw + 2, badge.height()), Qt::AlignVCenter | Qt::AlignLeft, upscaled);
        }
        p.setClipping(false);
        p.setPen(QPen(Theme::ink(hovering ? 0.28 : 0.14), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);
    }

    void mousePressEvent(QMouseEvent* e) override {
        const QPointF at = e->position();
        moved_ = false;
        pressAt_ = at;
        if ((player_.isPlaying() || underMouse()) && scrubRect().adjusted(0, -4, 0, 4).contains(at)) {
            scrubbing_ = true;
            player_.seek((at.x() - scrubRect().left()) / std::max(1.0, scrubRect().width()));
            return;
        }
        if (showsVideo && crop && geometry().second.contains(at)) {
            dragStart_ = QPointF(*reframeX, *reframeY);
            setCursor(Qt::ClosedHandCursor);
        }
    }
    void mouseMoveEvent(QMouseEvent* e) override {
        const QPointF at = e->position();
        lastMouse_ = at;
        if (scrubbing_) {
            player_.seek((at.x() - scrubRect().left()) / std::max(1.0, scrubRect().width()));
            return;
        }
        if (dragStart_) {
            if ((at - pressAt_).manhattanLength() >= 1) moved_ = true;
            const auto [picture, window] = geometry();
            const double hw = window.width() / 2 / picture.width(), hh = window.height() / 2 / picture.height();
            *reframeX = std::min(std::max(hw, dragStart_->x() + (at.x() - pressAt_.x()) / picture.width()), 1 - hw);
            *reframeY = std::min(std::max(hh, dragStart_->y() + (at.y() - pressAt_.y()) / picture.height()), 1 - hh);
            update();
            return;
        }
        setCursor(showsVideo && crop && geometry().second.contains(at) ? Qt::OpenHandCursor : Qt::ArrowCursor);
        update();
    }
    void mouseReleaseEvent(QMouseEvent* e) override {
        const bool wasDrag = (dragStart_ && moved_) || scrubbing_;
        scrubbing_ = false;
        if (dragStart_) setCursor(Qt::OpenHandCursor);
        dragStart_.reset();
        if (!wasDrag && rect().contains(e->position().toPoint())) player_.toggle();
        update();
    }
    void enterEvent(QEnterEvent*) override { update(); }
    void leaveEvent(QEvent*) override { lastMouse_ = QPointF(-1, -1); update(); }

private:
    ExportPreviewPlayer& player_;
    bool scrubbing_ = false;
    bool moved_ = false;
    QPointF pressAt_, lastMouse_{-1, -1};
    std::optional<QPointF> dragStart_;
};

// MARK: - The preview player

ExportPreviewPlayer::ExportPreviewPlayer(Controller& c, QObject* parent) : QObject(parent), c_(c) {
    clock_.setInterval(33);
    connect(&clock_, &QTimer::timeout, this, [this] {
        if (!engine_ || duration_ <= 0) return;
        progress_ = std::clamp(engine_->currentTime() / duration_, 0.0, 1.0);
        emit changed();
    });
}

ExportPreviewPlayer::~ExportPreviewPlayer() { stop(); }

void ExportPreviewPlayer::load(const Project& p) {
    if (playing_) pause();
    if (!engine_) {
        engine_ = std::make_unique<PlaybackEngine>(c_.media(), c_.sound());
        connect(engine_.get(), &PlaybackEngine::frameReady, this, [this](const QImage& f, double) { frame_ = f; emit changed(); });
        connect(engine_.get(), &PlaybackEngine::ended, this, [this] {
            playing_ = false;
            clock_.stop();
            engine_->seek(0);
            progress_ = 0;
            emit changed();
        });
    }
    // At most 960 on the long side, in even numbers.
    const double scale = std::min(1.0, 960.0 / std::max(p.width, p.height));
    const int w = std::max(2, int(std::round(p.width * scale / 2)) * 2), h = std::max(2, int(std::round(p.height * scale / 2)) * 2);
    engine_->setPreviewSize(w, h);
    // Open on the frame under the playhead; playing from the very end starts over.
    // (For an in/out export, the playhead is measured from the range's start.)
    const double whole = c_.model().project().duration();
    const double from = p.duration() == whole ? c_.model().playhead() : 0;
    const double t = std::min(std::max(0.0, from), std::max(0.0, p.duration() - 1 / std::max(1.0, p.fps)));
    duration_ = p.duration();
    engine_->rebuild(p, t);
    engine_->seek(t);
    progress_ = duration_ > 0 ? t / duration_ : 0;
    ready_ = duration_ > 0;
    emit changed();
}

void ExportPreviewPlayer::toggle() {
    if (!ready_ || !engine_) return;
    if (playing_) { pause(); return; }
    if (engine_->currentTime() >= duration_ - 1e-3) engine_->seek(0);
    engine_->play();
    playing_ = true;
    clock_.start();
    emit changed();
}

void ExportPreviewPlayer::pause() {
    if (engine_) engine_->pause();
    playing_ = false;
    clock_.stop();
    emit changed();
}

void ExportPreviewPlayer::seek(double fraction) {
    if (!ready_ || duration_ <= 0 || !engine_) return;
    progress_ = std::clamp(fraction, 0.0, 1.0);
    engine_->seek(progress_ * duration_);
    emit changed();
}

void ExportPreviewPlayer::stop() {
    if (engine_) {
        engine_->pause();
        engine_.reset();
    }
    playing_ = false;
    ready_ = false;
    clock_.stop();
}

// MARK: - The sheet

const std::vector<std::pair<QString, std::optional<double>>>& ExportDialog::loudnessTargets() {
    static const std::vector<std::pair<QString, std::optional<double>>> t = {
        {"As mixed", std::nullopt}, {"−14 LUFS · web, YouTube", -14.0}, {"−16 LUFS · podcasts", -16.0}, {"−23 LUFS · broadcast", -23.0}};
    return t;
}

QString ExportDialog::loudnessLabel(std::optional<double> v) {
    if (!v) return QStringLiteral("As mixed");
    return QStringLiteral("%1 LUFS").arg(int(*v)).replace(u'-', QStringLiteral("−"));
}

QString ExportDialog::rangeLength(double s) {
    if (s < 60) return s < 10 ? QString::asprintf("%.1fs", s) : QStringLiteral("%1s").arg(int(std::round(s)));
    return Timecode::shortString(s);
}

QString ExportDialog::estimatedSize(const ExportSettings& settings, const Project& p) {
    double bits;
    if (settings.format == ExportSettings::Format::mp4) {
        const auto [w, h] = settings.renderSize(p);
        bits = double(settings.videoBitrate(w, h, p.fps)) + (settings.includeAudio ? 256'000 : 0);
    } else {
        bits = 48000.0 * 24 * 2;
    }
    const double megabytes = bits * settings.output(p).duration() / 8 / 1'000'000;
    return megabytes >= 1000 ? QString::asprintf("~%.1f GB", megabytes / 1000) : QString::asprintf("~%.0f MB", std::max(1.0, megabytes));
}

std::vector<std::pair<QString, std::optional<int>>> ExportDialog::heights(const ExportSettings& settings, const Project& p) {
    const bool vertical = p.height > p.width;
    const std::vector<std::pair<QString, int>> base = {{"4K", 2160}, {"1440p", 1440}, {"1080p", 1080}, {"720p", 720}};
    auto size = [&](std::optional<int> h) {
        ExportSettings s = settings;
        s.height = h;
        return s.renderSize(p);
    };
    const auto [sw, sh] = size(std::nullopt);
    std::vector<std::pair<QString, std::optional<int>>> out{{QStringLiteral("Source (%1 × %2)").arg(sw).arg(sh), std::nullopt}};
    for (const auto& [label, height] : base) {
        // A crop to another shape names its short side; so does a vertical sequence.
        const int h = settings.shape == ExportSettings::Shape::original && vertical ? int(std::round(double(height) * p.height / p.width)) : height;
        const auto [w2, h2] = size(h);
        out.push_back({QStringLiteral("%1 (%2 × %3)").arg(label).arg(w2).arg(h2), h});
    }
    return out;
}

ExportDialog::ExportDialog(Controller& c, QWidget* parent) : QDialog(parent), c_(c) {
    setWindowTitle(QStringLiteral("Export"));
    setObjectName(QStringLiteral("exportSheet"));
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(QStringLiteral("#exportSheet { background: %1; }").arg(Theme::hex(Theme::p().sheet).name()));
    EditorModel& m = c_.model();
    const Project& p = m.project();
    name_ = p.exportName.value_or(m.title());
    if (p.exportDir && QFileInfo(*p.exportDir).isDir()) {
        folder_ = *p.exportDir;
    } else {
        // Next to the project file, or the Desktop for a project that hasn't been saved.
        folder_ = !m.fileName().isEmpty() ? QFileInfo(m.fileName()).absolutePath()
                                          : QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
        if (folder_.isEmpty() || !QFileInfo(folder_).isDir()) folder_ = QDir::homePath();
    }
    m.pause();
    if (!QSettings().value(QLatin1String(FCPXMLExporter::enabledKey), false).toBool() && settings_.format == ExportSettings::Format::fcpxml)
        settings_.format = ExportSettings::Format::mp4;
    settings_.rangeOnly = p.playRange().has_value();
    player_ = std::make_unique<ExportPreviewPlayer>(c_, this);

    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(24, 20, 24, 22);
    v->setSpacing(0);
    auto* title = new QLabel(QStringLiteral("Export"));
    title->setFont(Theme::font(16, 600));
    v->addWidget(title);
    v->addSpacing(16);
    auto* columns = new QHBoxLayout;
    columns->setSpacing(20);
    formHost_ = new QWidget;
    formHost_->setFixedWidth(284);
    form_ = new QVBoxLayout(formHost_);
    form_->setContentsMargins(0, 0, 0, 0);
    form_->setSpacing(8);
    columns->addWidget(formHost_, 0, Qt::AlignVCenter);
    auto* divider = new QWidget;
    divider->setFixedWidth(1);
    divider->setAttribute(Qt::WA_StyledBackground);
    divider->setStyleSheet(QStringLiteral("background: %1;").arg(Theme::ink(0.08).name(QColor::HexArgb)));
    columns->addWidget(divider);
    auto* summary = new QVBoxLayout;
    summary->setSpacing(12);
    preview_ = new ExportPreviewBox(*player_);
    summary->addWidget(preview_);
    xmlBox_ = new QWidget;
    xmlBox_->setFixedSize(previewWidth, int(std::round(previewWidth * 9.0 / 16)));
    summary->addWidget(xmlBox_);
    stats_ = new QWidget;
    stats_->setFixedWidth(previewWidth);
    summary->addWidget(stats_);
    columns->addLayout(summary);
    v->addLayout(columns);
    v->addSpacing(20);
    auto* footer = new QHBoxLayout;
    footer->setSpacing(10);
    failure_ = new QLabel;
    failure_->setObjectName(QStringLiteral("exportFailure"));
    failure_->setFont(Theme::font(11.5));
    failure_->setWordWrap(true);
    failure_->setStyleSheet(QStringLiteral("color: #FF7A6B;"));
    failure_->hide();
    footer->addWidget(failure_, 1);
    footer->addStretch();
    auto* cancel = new PillButton(QStringLiteral("Cancel"));
    exportButton_ = new PillButton(QStringLiteral("Export"), true);
    exportButton_->setObjectName(QStringLiteral("exportStart"));
    exportButton_->setDefault(true);
    exportButton_->setEnabled(p.duration() > 0);
    connect(cancel, &QPushButton::clicked, this, &ExportDialog::reject);
    connect(exportButton_, &QPushButton::clicked, this, &ExportDialog::start);
    footer->addWidget(cancel);
    footer->addWidget(exportButton_);
    v->addLayout(footer);
    buildForm();
    reloadPreview();
    // Don't open with the filename selected; it reads as an error state.
    exportButton_->setFocus();
}

ExportDialog::~ExportDialog() {
    if (player_) player_->stop();
}

void ExportDialog::reject() {
    if (player_) player_->stop();
    QDialog::reject();
}

QWidget* ExportDialog::row(const QString& title, QWidget* field) {
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(0);
    auto* l = new QLabel(title);
    l->setFont(Theme::font(11.5));
    l->setStyleSheet(QStringLiteral("color: %1;").arg(sheetLabel().name()));
    l->setFixedWidth(84);
    h->addWidget(l);
    h->addWidget(field, 1);
    return w;
}

void ExportDialog::buildForm() {
    // The rows change with the format: built again each time.
    while (QLayoutItem* item = form_->takeAt(0)) {
        if (QWidget* w = item->widget()) w->deleteLater();
        delete item;
    }
    const Project& p = c_.model().project();
    const bool video = settings_.format == ExportSettings::Format::mp4;
    const bool xml = settings_.format == ExportSettings::Format::fcpxml;
    const int h = fieldHeight;
    auto menuField = [h](const QString& label) {
        auto* f = new MenuField(label, h);
        return f;
    };
    // Filename: the name takes the row and scrolls inside it; the extension Editroom adds stays pinned at the end.
    auto* nameBox = new QWidget;
    nameBox->setObjectName(QStringLiteral("exportName"));
    nameBox->setFixedHeight(h);
    nameBox->setAttribute(Qt::WA_StyledBackground);
    nameBox->setStyleSheet(QStringLiteral("#exportName { background: %1; border: 1px solid %2; border-radius: 8px; }")
                               .arg(Theme::field().name(QColor::HexArgb), Theme::ink(0.05).name(QColor::HexArgb)));
    auto* nh = new QHBoxLayout(nameBox);
    nh->setContentsMargins(11, 0, 11, 0);
    nh->setSpacing(6);
    nameField_ = new QLineEdit(name_);
    nameField_->setObjectName(QStringLiteral("exportNameField"));
    nameField_->setFrame(false);
    nameField_->setFont(Theme::font(11.5, 500));
    nameField_->setStyleSheet(QStringLiteral("QLineEdit { background: transparent; border: none; padding: 0; }"));
    connect(nameField_, &QLineEdit::textChanged, this, [this](const QString& t) { name_ = t; });
    nh->addWidget(nameField_, 1);
    ext_ = new QLabel(QStringLiteral(".") + settings_.fileExtension());
    ext_->setFont(Theme::font(11.5, 500));
    ext_->setStyleSheet(QStringLiteral("color: %1;").arg(sheetLabel().name()));
    nh->addWidget(ext_);
    form_->addWidget(row(QStringLiteral("Filename"), nameBox));
    auto* folder = new FolderButton;
    folder->setFolder(folder_);
    connect(folder, &QAbstractButton::clicked, this, [this, folder] { chooseFolder(); folder->setFolder(folder_); });
    form_->addWidget(row(QStringLiteral("Location"), folder));
    if (auto r = p.playRange()) {
        const QString inOut = QStringLiteral("In to out · ") + rangeLength(r->end - r->start);
        auto* range = menuField(settings_.rangeOnly ? inOut : QStringLiteral("Whole timeline"));
        range->setObjectName(QStringLiteral("exportRange"));
        range->menu()->addAction(inOut, this, [this] { settings_.rangeOnly = true; buildForm(); reloadPreview(); });
        range->menu()->addAction(QStringLiteral("Whole timeline"), this, [this] { settings_.rangeOnly = false; buildForm(); reloadPreview(); });
        form_->addWidget(row(QStringLiteral("Range"), range));
    }
    auto* format = menuField(video ? QStringLiteral("MP4 Video") : xml ? QStringLiteral("FCPXML Timeline") : QStringLiteral("WAV Audio"));
    format->setObjectName(QStringLiteral("exportFormat"));
    format->setSymbol(video ? QStringLiteral("film") : xml ? QStringLiteral("chevron.left.forwardslash.chevron.right") : QStringLiteral("waveform"));
    auto setFormat = [this](ExportSettings::Format f) {
        settings_.format = f;
        buildForm();
        refreshSummary();
    };
    format->menu()->addAction(QStringLiteral("MP4 Video"), this, [setFormat] { setFormat(ExportSettings::Format::mp4); });
    format->menu()->addAction(QStringLiteral("WAV Audio"), this, [setFormat] { setFormat(ExportSettings::Format::wav); });
    if (QSettings().value(QLatin1String(FCPXMLExporter::enabledKey), false).toBool()) {
        format->menu()->addSeparator();
        format->menu()->addAction(QStringLiteral("FCPXML Timeline"), this, [setFormat] { setFormat(ExportSettings::Format::fcpxml); });
    }
    form_->addWidget(row(QStringLiteral("Format"), format));
    if (video) {
        const auto hs = heights(settings_, p);
        QString current = hs.front().first;
        for (const auto& [label, height] : hs) if (height == settings_.height) current = label;
        auto* res = menuField(current);
        res->setObjectName(QStringLiteral("exportResolution"));
        for (const auto& [label, height] : hs) {
            const auto ht = height;
            res->menu()->addAction(label, this, [this, ht] { settings_.height = ht; buildForm(); refreshSummary(); });
        }
        form_->addWidget(row(QStringLiteral("Resolution"), res));
        auto* shape = menuField(ExportSettings::label(settings_.shape));
        shape->setObjectName(QStringLiteral("exportShape"));
        for (auto s : {ExportSettings::Shape::original, ExportSettings::Shape::vertical, ExportSettings::Shape::square, ExportSettings::Shape::portrait}) {
            shape->menu()->addAction(ExportSettings::label(s), this, [this, s] {
                settings_.shape = s;
                settings_.reframeX = settings_.reframeY = 0.5;
                buildForm();
                refreshSummary();
            });
        }
        form_->addWidget(row(QStringLiteral("Shape"), shape));
        if (p.isHDR()) {
            // An HDR project is always 10-bit HEVC in HLG (H.264 can't carry HDR).
            auto* codec = menuField(QStringLiteral("HEVC · HDR (HLG)"));
            codec->menu()->addAction(QStringLiteral("HEVC · HDR (HLG, 10-bit)"));
            codec->menu()->addAction(QStringLiteral("H.264 can't carry HDR. For an SDR file, set the sequence to SDR."))->setEnabled(false);
            form_->addWidget(row(QStringLiteral("Codec"), codec));
        } else {
            auto* codec = menuField(ExportSettings::label(settings_.codec));
            codec->setObjectName(QStringLiteral("exportCodec"));
            for (auto k : {ExportSettings::Codec::h264, ExportSettings::Codec::hevc})
                codec->menu()->addAction(ExportSettings::label(k), this, [this, k] { settings_.codec = k; buildForm(); refreshSummary(); });
            form_->addWidget(row(QStringLiteral("Codec"), codec));
        }
        auto* quality = menuField(settings_.quality == ExportSettings::Quality::high ? QStringLiteral("High") : QStringLiteral("Web"));
        quality->setObjectName(QStringLiteral("exportQuality"));
        quality->menu()->addAction(QStringLiteral("High"), this, [this] { settings_.quality = ExportSettings::Quality::high; buildForm(); refreshSummary(); });
        quality->menu()->addAction(QStringLiteral("Web"), this, [this] { settings_.quality = ExportSettings::Quality::web; buildForm(); refreshSummary(); });
        form_->addWidget(row(QStringLiteral("Quality"), quality));
    }
    if (!xml) {
        // Whether there's sound, and how loud: one menu ("No audio" only for video; a WAV is its sound).
        auto* audio = menuField(video && !settings_.includeAudio ? QStringLiteral("No audio") : loudnessLabel(settings_.loudness));
        audio->setObjectName(QStringLiteral("exportAudio"));
        if (video) {
            audio->menu()->addAction(QStringLiteral("No audio"), this, [this] { settings_.includeAudio = false; buildForm(); refreshSummary(); });
            audio->menu()->addSeparator();
        }
        for (const auto& [label, value] : loudnessTargets()) {
            const auto target = value;
            audio->menu()->addAction(label, this, [this, target] {
                settings_.includeAudio = true;
                settings_.loudness = target;
                buildForm();
                refreshSummary();
            });
        }
        form_->addWidget(row(QStringLiteral("Audio"), audio));
    } else {
        auto* note = new QLabel(QStringLiteral("For Final Cut Pro and DaVinci Resolve. References original media files on disk without rendering."));
        note->setWordWrap(true);
        note->setFont(Theme::font(11));
        note->setStyleSheet(QStringLiteral("color: %1; padding-top: 4px;").arg(sheetLabel().name()));
        form_->addWidget(note);
    }
}

void ExportDialog::refreshSummary() {
    const Project& p = c_.model().project();
    const bool video = settings_.format == ExportSettings::Format::mp4;
    const bool xml = settings_.format == ExportSettings::Format::fcpxml;
    if (ext_) ext_->setText(QStringLiteral(".") + settings_.fileExtension());
    const auto [w, h] = settings_.renderSize(p);
    preview_->setVisible(!xml);
    xmlBox_->setVisible(xml);
    if (xml && player_->isPlaying()) player_->pause();
    preview_->showsVideo = video;
    preview_->projectAspect = p.aspect();
    preview_->crop = video && settings_.crops(p) ? std::optional<QSizeF>(QSizeF(w, h)) : std::nullopt;
    preview_->reframeX = &settings_.reframeX;
    preview_->reframeY = &settings_.reframeY;
    preview_->upscaled = video && std::max(w, h) > std::max(p.width, p.height) + 1 ? QStringLiteral("Upscaled from %1p").arg(std::min(p.width, p.height)) : QString();
    preview_->update();

    // The FCPXML summary: what's in the timeline and what goes over.
    if (xml) {
        delete xmlBox_->layout();
        for (QWidget* c : xmlBox_->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) delete c;
        const Project out = settings_.output(p);
        int vClips = 0, aClips = 0;
        for (const auto& c : out.clips) (c.kind == ClipKind::audio ? aClips : vClips)++;
        const int markers = out.markers ? int(out.markers->size()) : 0;
        xmlBox_->setObjectName(QStringLiteral("exportXMLSummary"));
        xmlBox_->setAttribute(Qt::WA_StyledBackground);
        xmlBox_->setStyleSheet(QStringLiteral("#exportXMLSummary { background: %1; border: 1px solid %2; border-radius: 8px; }")
                                   .arg(Theme::hex(Theme::p().sheetField).name(QColor::HexArgb), Theme::hex(Theme::p().sheetFieldStroke).name(QColor::HexArgb)));
        auto* v = new QVBoxLayout(xmlBox_);
        v->setContentsMargins(14, 14, 14, 14);
        v->setSpacing(10);
        auto* top = new QHBoxLayout;
        auto* heading = new QLabel(QStringLiteral("FCPXML 1.10 TIMELINE"));
        QFont hf = Theme::font(10, 600);
        hf.setLetterSpacing(QFont::AbsoluteSpacing, 1.1);
        heading->setFont(hf);
        heading->setStyleSheet(QStringLiteral("color: %1;").arg(sheetLabel().name()));
        top->addWidget(heading);
        top->addStretch();
        auto* length = new QLabel(rangeLength(out.duration()));
        length->setFont(Theme::mono(11));
        length->setStyleSheet(QStringLiteral("color: %1;").arg(sheetLabel().name()));
        top->addWidget(length);
        v->addLayout(top);
        auto line = [&](const QString& symbol, const QString& text) {
            auto* r = new QHBoxLayout;
            r->setSpacing(8);
            auto* icon = new QLabel;
            icon->setFixedWidth(14);
            icon->setPixmap(Symbols::icon(symbol, 11, sheetLabel()).pixmap(15, 15));
            r->addWidget(icon);
            auto* l = new QLabel(text);
            l->setFont(Theme::font(11.5));
            l->setWordWrap(true);
            r->addWidget(l, 1);
            v->addLayout(r);
        };
        v->addSpacing(-4);
        line(QStringLiteral("film"), QStringLiteral("%1 video tracks · %2 clips").arg(out.videoTracks.size()).arg(vClips));
        line(QStringLiteral("waveform"), QStringLiteral("%1 audio tracks · %2 clips").arg(out.audioTracks.size()).arg(aClips));
        if (std::any_of(out.clips.begin(), out.clips.end(), [](const Clip& c) { return c.recording.has_value(); }))
            line(QStringLiteral("exclamationmark.triangle"), QStringLiteral("Recording choices aren't included: pick them again in the other app"));
        line(QStringLiteral("slider.horizontal.3"), QStringLiteral("Cuts, transforms, speed, dissolves, audio levels%1")
                                                       .arg(markers > 0 ? QStringLiteral(", %1 markers").arg(markers) : QString()));
        v->addStretch();
        auto* note = new QLabel(QStringLiteral("EditroomLX-only effects (color grades, voice isolation, equalizers, speed ramps) don't transfer via XML."));
        note->setWordWrap(true);
        note->setFont(Theme::font(10.5));
        QColor nc = sheetLabel();
        nc.setAlphaF(0.8f);
        note->setStyleSheet(QStringLiteral("color: %1;").arg(nc.name(QColor::HexArgb)));
        v->addWidget(note);
    }

    // Spread edge to edge under the preview: first item flush left, last flush right.
    delete stats_->layout();
    for (QWidget* c : stats_->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) delete c;
    auto* s = new QHBoxLayout(stats_);
    s->setContentsMargins(4, 0, 4, 0);
    s->setSpacing(0);
    auto spread = [s] {
        s->addStretch();
        s->addSpacing(8);
        s->addWidget(statDivider());
        s->addSpacing(8);
        s->addStretch();
    };
    if (xml) {
        const Project out = settings_.output(p);
        s->addWidget(stat(QStringLiteral("chevron.left.forwardslash.chevron.right"), QStringLiteral("FCPXML 1.10")));
        spread();
        s->addWidget(stat(QString(), QStringLiteral("%1 × %2 · %3").arg(out.width).arg(out.height).arg(fpsLabel(out.fps))));
        spread();
        s->addWidget(stat(QStringLiteral("doc"), QStringLiteral("%1 clips").arg(out.clips.size())));
    } else if (video) {
        s->addWidget(stat(QStringLiteral("display"), QStringLiteral("%1 × %2").arg(w).arg(h)));
        spread();
        s->addWidget(stat(QString(), fpsLabel(p.fps)));
        spread();
        s->addWidget(stat(QStringLiteral("doc"), estimatedSize(settings_, p)));
    } else {
        s->addWidget(stat(QStringLiteral("waveform"), QStringLiteral("48 kHz · 24-bit")));
        spread();
        s->addWidget(stat(QStringLiteral("doc"), estimatedSize(settings_, p)));
    }
}

void ExportDialog::reloadPreview() {
    player_->load(settings_.output(c_.model().project()));
    refreshSummary();
}

void ExportDialog::chooseFolder() {
    QFileDialog d(this, QString(), folder_);
    d.setFileMode(QFileDialog::Directory);
    d.setOption(QFileDialog::ShowDirsOnly);
    d.setLabelText(QFileDialog::Accept, QStringLiteral("Choose"));
    if (d.exec() == QDialog::Accepted && !d.selectedFiles().isEmpty()) folder_ = d.selectedFiles().front();
}

void ExportDialog::start() {
    EditorModel& m = c_.model();
    m.pause();
    player_->pause();
    QString clean = name_.trimmed().replace(u'/', u'-');
    if (clean.isEmpty()) clean = m.title();
    name_ = clean;
    if (nameField_) nameField_->setText(clean);
    const QString path = QDir(folder_).filePath(clean + u'.' + settings_.fileExtension());
    if (QFileInfo::exists(path)) {
        const int k = Alert::run(this, QStringLiteral("Replace “%1”?").arg(QFileInfo(path).fileName()),
                                 QStringLiteral("A file with this name already exists in %1.").arg(QFileInfo(folder_).fileName()),
                                 {QStringLiteral("Replace"), QStringLiteral("Cancel")});
        if (k != 0) return;
    }
    m.commitLive();
    const Project& p = m.project();
    auto fail = [this](const QString& why) {
        failure_->setText(why);
        failure_->show();
    };
    if (settings_.format == ExportSettings::Format::wav && std::none_of(p.clips.begin(), p.clips.end(), [](const Clip& c) { return c.kind == ClipKind::audio; })) {
        fail(QStringLiteral("There's no audio on the timeline."));
        return;
    }
    if (settings_.format == ExportSettings::Format::fcpxml && p.clips.empty()) {
        fail(QStringLiteral("There's nothing on the timeline."));
        return;
    }
    m.setExportTarget(clean, folder_);
    // It runs in the background; the title strip shows how it's going.
    c_.exports().add(m.project(), settings_, path);
    player_->stop();
    QDialog::accept();
}

} // namespace er
