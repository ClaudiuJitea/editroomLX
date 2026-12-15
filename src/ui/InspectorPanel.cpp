#include "InspectorPanel.h"
#include "InspectorGraphs.h"
#include "InspectorWidgets.h"
#include "Symbols.h"
#include "Theme.h"
#include "model/ColorGrade.h"
#include <QFileDialog>
#include <QMenu>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPlainTextEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace er {

namespace {

const std::vector<std::tuple<QString, int, int>> kSizes = {
    {"4K  3840 × 2160", 3840, 2160}, {"1440p  2560 × 1440", 2560, 1440}, {"1080p  1920 × 1080", 1920, 1080},
    {"720p  1280 × 720", 1280, 720}, {"Vertical  1080 × 1920", 1080, 1920}, {"Vertical 4K  2160 × 3840", 2160, 3840},
    {"Square  1080 × 1080", 1080, 1080}};

const Clip* findClip(const Project& p, const Uuid& id) {
    auto i = p.index(id);
    return i ? &p.clips[*i] : nullptr;
}

/// The header's icon: an SF Symbol stand-in, or the solid's swatch.
class HeaderIcon : public QWidget {
public:
    explicit HeaderIcon(QWidget* parent) : QWidget(parent) { setFixedSize(18, 18); }
    void set(const QString& s) { symbol_ = s; update(); }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (symbol_ == QStringLiteral("solid")) {
            // SolidIcon, 15 × 11: a filled frame.
            p.setPen(Qt::NoPen);
            p.setBrush(Theme::textDim());
            p.drawRoundedRect(QRectF(1.5, 3.5, 15, 11), 2.5, 2.5);
            return;
        }
        Symbols::draw(p, symbol_, QPointF(9, 9), 12, Theme::textDim(), 500);
    }
private:
    QString symbol_;
};

/// The clip-length-style number formats.
QString seconds2(double v) { return QString::asprintf("%.2fs", v); }
QString whole(double v) { return QString::number(qint64(std::round(v))); }
QString signed2(double v) { return QString::asprintf("%+.2f", v); }

} // namespace

InspectorPanel::InspectorPanel(Controller& c, QWidget* parent) : QWidget(parent), c_(c) {
    setObjectName(QStringLiteral("inspector"));
    setAutoFillBackground(false);
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    header_ = new QWidget;
    header_->setFixedHeight(44);
    auto* h = new QHBoxLayout(header_);
    h->setContentsMargins(16, 0, 16, 0);
    h->setSpacing(9);
    auto* icon = new HeaderIcon(header_);
    h->addWidget(icon);
    headerTitle_ = new QLabel;
    headerTitle_->setFont(Theme::font(13, 600));
    headerTitle_->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::text().name()));
    h->addWidget(headerTitle_, 1);
    // The + (add an effect, or paste one) and the ⋮ (the picked clips' properties as a whole).
    addButton_ = new GlyphMenuButton(GlyphMenuButton::Glyph::plus, QStringLiteral("Add effect"), [this](QMenu* m) { fillAddEffect(m); }, header_);
    propsButton_ = new GlyphMenuButton(GlyphMenuButton::Glyph::ellipsisVertical, QStringLiteral("Clip properties"), [this](QMenu* m) { fillProperties(m); }, header_);
    h->addWidget(addButton_);
    h->addWidget(propsButton_);
    v->addWidget(header_);
    scroll_ = new QScrollArea;
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; }"));
    v->addWidget(scroll_, 1);
    onRefresh([this, icon] {
        const auto clips = selected();
        headerTitle_->setText(title(clips));
        icon->set(headerSymbol(clips));
        propsButton_->setVisible(!clips.empty());
        addButton_->setVisible(!clips.empty() && addButton_->hasItems());
    });
    connect(&model(), &EditorModel::selectionChanged, this, &InspectorPanel::changed);
    connect(&model(), &EditorModel::changed, this, &InspectorPanel::changed);
    rebuild();
}

void InspectorPanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), Theme::panel());
}

std::vector<Clip> InspectorPanel::selected() const {
    std::vector<Clip> out;
    for (const auto& c : model().project().clips) if (model().selection().count(c.id)) out.push_back(c);
    return out;
}

/// Captions picked, or the caption track's header clicked.
bool InspectorPanel::showsCaptions() const {
    return model().project().captions && (model().captionsFocused() || !model().captionSelection().empty());
}

static const Clip* primary(const std::vector<Clip>& clips) {
    for (const auto& c : clips) if (c.kind != ClipKind::audio) return &c;
    return clips.empty() ? nullptr : &clips.front();
}

static size_t groups(const std::vector<Clip>& clips) {
    std::set<Uuid> g;
    for (const auto& c : clips) g.insert(c.linkID.value_or(c.id));
    return g.size();
}

QString InspectorPanel::title(const std::vector<Clip>& clips) const {
    if (clips.empty() && showsCaptions()) {
        const size_t n = model().captionSelection().size();
        return n > 1 ? QStringLiteral("%1 captions").arg(n) : n == 1 ? QStringLiteral("Caption") : QStringLiteral("Captions");
    }
    if (clips.empty()) return QStringLiteral("Sequence");
    if (groups(clips) == 1) if (const Clip* c = primary(clips)) return model().project().name(*c);
    return QStringLiteral("%1 clips").arg(clips.size());
}

QString InspectorPanel::headerSymbol(const std::vector<Clip>& clips) const {
    if (!clips.empty() && std::all_of(clips.begin(), clips.end(), [](const Clip& c) { return c.kind == ClipKind::solid; })) return QStringLiteral("solid");
    if (clips.empty() && showsCaptions()) return QStringLiteral("captions.bubble");
    const Clip* c = primary(clips);
    if (!c) return QStringLiteral("rectangle.on.rectangle");
    if (groups(clips) > 1) return QStringLiteral("square.stack");
    switch (c->kind) {
    case ClipKind::video: return QStringLiteral("film");
    case ClipKind::audio: return QStringLiteral("waveform");
    case ClipKind::image: return QStringLiteral("photo");
    case ClipKind::text: return QStringLiteral("textformat");
    case ClipKind::solid: return QStringLiteral("square.fill");
    }
    return {};
}

// MARK: Rebuilding

/// Everything that decides which rows there are (not their values, which are refreshed in place).
QByteArray InspectorPanel::signature() const {
    const EditorModel& m = model();
    const Project& p = m.project();
    QByteArray k;
    auto add = [&k](const QByteArray& b) { k += b; k += '|'; };
    const auto clips = selected();
    if (clips.empty() && showsCaptions()) {
        add("captions");
        std::vector<QString> picked;
        for (const auto& b : m.captionBlocks()) if (m.captionSelection().count(b.id())) picked.push_back(b.id());
        add(QByteArray::number(int(picked.size())));
        if (picked.size() == 1) add(picked.front().toUtf8());
        add(m.captionsWaiting() ? "w" : "-");
        if (p.captions) {
            // What changes the sections' shape: the shadow there and on (faded rows), the alignment (the X range), moved.
            const CaptionStyle& st = p.captions->style;
            add(st.shadow ? (st.showsShadow() ? "s1" : "s0") : "-");
            add(QByteArray::number(int(st.alignment())));
            add(st.x || std::abs(st.y - CaptionStyle().y) > 1e-6 ? "moved" : "-");
            CaptionStyle plain;
            plain.shadow = st.shadow; plain.x = st.x; plain.y = st.y;
            add(st == plain ? "plain" : "-");
        }
        add(c_.transcripts().unsupportedLanguage().toUtf8());
        return k;
    }
    if (clips.empty()) {
        bool hasVideo = false;
        for (const auto& a : p.assets) if (a.kind == MediaKind::video) hasVideo = true;
        add("sequence");
        add(!p.settingsLocked && !hasVideo ? "note" : "-");
        add(p.isHDR() ? "hdr" : "sdr");
        return k;
    }
    add(rampOrigin_ ? "ramping" : "-");
    for (const auto& c : clips) {
        add(c.id.toByteArray());
        add(QByteArray::number(int(c.kind)));
        add(c.isRamped() ? "r" : "-");
        add(std::abs(c.speed - 1) > 0.001 ? "s" : "-");
        add(std::abs(c.gainDB) > 0.001 ? "g" : "-");
        const ClipTransform t = c.transform.value_or(ClipTransform());
        add(t.isIdentity() ? "i" : "-");
        add(t.zoom ? "z" : "-");
        add(t.xMove ? "xm" : "-");
        add(t.yMove ? "ym" : "-");
        add(t.fills() ? "f" : "-");
        add(std::abs(c.text.x - 0.5) < 1e-6 && std::abs(c.text.y - 0.5) < 1e-6 ? "c" : "-");
        add(c.fadeIn > 0 || c.fadeOut > 0 ? "fade" : "-");
        const ColorGrade g = c.grade.value_or(ColorGrade());
        add(g.isNeutral() ? "n" : "-");
        add(g.off ? "off" : "on");
        add(g.look ? "l" : "-");
        // The transitions either side, when it's the only picture.
        const Clip* before = p.previousTouching(c);
        const Clip* after = p.nextTouching(c);
        add(before ? before->id.toByteArray() : "-");
        add(after ? after->id.toByteArray() + (after->transitionIn ? "t" : "-") : "-");
        add(c.transitionIn ? "t" : "-");
        // The added effects, and whether each is on (an effect that's off is shown faded).
        auto fx = [&](bool has, bool on) { add(!has ? "-" : on ? "1" : "0"); };
        fx(c.grade.has_value(), true);
        fx(c.hueSaturation.has_value(), c.hueSaturation && c.hueSaturation->on);
        fx(c.levels.has_value(), c.levels && c.levels->on);
        fx(c.grain.has_value(), c.grain && c.grain->on);
        fx(c.mask.has_value(), c.mask && c.mask->on);
        fx(c.greenScreen.has_value(), c.greenScreen && c.greenScreen->on);
        fx(c.dropShadow.has_value(), c.dropShadow && c.dropShadow->on);
        fx(c.blend.has_value(), c.blend && c.blend->on);
        fx(c.voiceIsolation.has_value(), c.voiceIsolation && c.voiceIsolation->on);
        fx(c.eq.has_value(), c.eq && c.eq->on);
        fx(c.text.outline.has_value(), c.text.showsOutline());
        fx(c.text.shadow.has_value(), c.text.showsShadow());
        add(c.dropShadow && !c.mask && (!c.transform || (c.transform->scale >= 0.999 && !c.transform->zoom)) ? "full" : "-");
    }
    add(QByteArray::number(int(hueRange_)));
    return k;
}

void InspectorPanel::changed() {
    if (editing_ > 0) {
        pending_ = true;
        for (const auto& f : refreshers_) f();
        return;
    }
    if (signature() != shown_ || !body_) {
        // Rebuilt after the event that changed it (never from inside a row's own handler).
        QTimer::singleShot(0, this, [this] { if (signature() != shown_ || !body_) rebuild(); else for (const auto& f : refreshers_) f(); });
        for (const auto& f : refreshers_) f();
        return;
    }
    for (const auto& f : refreshers_) f();
}

void InspectorPanel::editing(bool began) {
    editing_ = std::max(0, editing_ + (began ? 1 : -1));
    if (!began && editing_ == 0 && pending_) {
        pending_ = false;
        QTimer::singleShot(0, this, &InspectorPanel::changed);
    }
}

void InspectorPanel::rebuild() {
    shown_ = signature();
    const int scrolled = scroll_->verticalScrollBar()->value();
    refreshers_.resize(1); // the header's
    body_ = new QWidget;
    auto* v = new QVBoxLayout(body_);
    v->setContentsMargins(16, 4, 16, 18);
    v->setSpacing(22);
    const auto clips = selected();
    if (clips.empty() && showsCaptions()) captionSection(v);
    else if (clips.empty()) sequenceSection(v);
    else clipSections(v, clips);
    v->addStretch();
    scroll_->setWidget(body_);
    scroll_->verticalScrollBar()->setValue(scrolled);
    for (const auto& f : refreshers_) f();
    if (!reveal_.isEmpty()) {
        // A section just added: scrolled into view once it's laid out.
        const QString t = reveal_;
        reveal_.clear();
        QTimer::singleShot(0, this, [this, t] {
            for (auto* s : body_->findChildren<InspectorSection*>())
                if (s->property("title").toString() == t) { scroll_->ensureWidgetVisible(s, 0, 40); break; }
        });
    }
    addButton_->setVisible(!clips.empty() && addButton_->hasItems());
}

// MARK: Captions

/// The picked caption's words, to retype, and the style every caption shares.
void InspectorPanel::captionSection(QVBoxLayout* v) {
    EditorModel& m = model();
    if (!m.project().captions) return;
    std::vector<CaptionBlock> picked;
    for (const auto& b : m.captionBlocks()) if (m.captionSelection().count(b.id())) picked.push_back(b);
    if (picked.size() == 1) {
        auto* s = new InspectorSection(QStringLiteral("Caption"));
        auto* field = new CaptionTextField(m, picked.front());
        s->add(field);
        s->add(note(QStringLiteral("Corrections apply wherever this clip is used. Delete removes these words from the captions.")));
        const QString id = picked.front().id();
        onRefresh([this, field, id] {
            for (const auto& b : model().captionBlocks()) if (b.id() == id) { field->setBlock(b); return; }
        });
        v->addWidget(s);
    }
    const CaptionStyle st = m.project().captions->style;
    auto done = [this](bool b) { editing(b); if (!b) model().commitLive(); };
    auto style = [this]() -> CaptionStyle { return model().project().captions ? model().project().captions->style : CaptionStyle(); };
    // Reset puts the look back as captions first had it; the shadow and the place have their own Reset.
    CaptionStyle plain;
    plain.shadow = st.shadow; plain.x = st.x; plain.y = st.y;
    auto* s = new InspectorSection(QStringLiteral("Style"));
    s->setMenu([this, plain, st](QMenu* menu) {
        addMenuAction(menu, QStringLiteral("Reset"), st == plain ? std::function<void()>() : [this, plain] { model().setCaptionStyle([plain](CaptionStyle& x) { x = plain; }); });
    });
    auto* font = new FontPicker(st.fontName.value_or(QString()), [this](const QString& family) {
        model().setCaptionStyle([family](CaptionStyle& x) { x.fontName = family.isEmpty() ? std::nullopt : std::optional<QString>(family); });
    });
    font->setFixedWidth(150);
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("textformat")), QStringLiteral("Font"), {font}));
    auto* weight = new Segments({QStringLiteral("Regular"), QStringLiteral("Bold")}, st.isBold() ? 1 : 0, [this](int i) {
        model().setCaptionStyle([i](CaptionStyle& x) { x.bold = i == 1 ? std::nullopt : std::optional<bool>(false); });
    });
    weight->setFixedWidth(150);
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("bold")), QStringLiteral("Weight"), {weight}));
    auto* size = new ParamRow({RowIcon::symbol(QStringLiteral("textformat.size")), QStringLiteral("Size"), st.size, CaptionStyle::sizeMin,
                               CaptionStyle::sizeMax, true, std::nullopt, whole, done,
                               [this](double val) { model().setCaptionStyle([val](CaptionStyle& x) { x.size = std::round(val); }, true); }});
    s->add(size);
    auto trackingFormat = [](double val) {
        const double r = std::round(val * 10) / 10;
        return r == std::round(r) ? QString::number(qint64(r)) + u'%' : QString::asprintf("%.1f%%", r);
    };
    auto* tracking = new ParamRow({RowIcon::symbol(QStringLiteral("arrow.left.and.right")), QStringLiteral("Tracking"), st.tracking.value_or(0),
                                   CaptionStyle::trackingMin, CaptionStyle::trackingMax, false, 0.5, trackingFormat, done, [this](double val) {
                                       const double r = std::round(val * 10) / 10;
                                       model().setCaptionStyle([r](CaptionStyle& x) { x.tracking = r == 0 ? std::nullopt : std::optional<double>(r); }, true);
                                   }});
    s->add(tracking);
    auto* align = new Segments({QStringLiteral("Left"), QStringLiteral("Center"), QStringLiteral("Right")}, int(st.alignment()), [this](int i) {
        model().setCaptionStyle([i](CaptionStyle& x) { x.align = i == 1 ? std::nullopt : std::optional<CaptionAlign>(CaptionAlign(i)); });
    });
    align->setFixedWidth(150);
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("text.aligncenter")), QStringLiteral("Align"), {align}));
    auto* words = new Segments({QStringLiteral("Together"), QStringLiteral("As said")}, st.reveals() ? 1 : 0, [this](int i) {
        model().setCaptionStyle([i](CaptionStyle& x) { x.reveal = i == 1 ? std::optional<bool>(true) : std::nullopt; });
    });
    words->setFixedWidth(150);
    words->setToolTip(QStringLiteral("Show each caption whole, or each word as it's said"));
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("text.word.spacing")), QStringLiteral("Words"), {words}));
    onRefresh([this, size, tracking, font, weight, align, words, style] {
        if (!model().project().captions) return;
        const CaptionStyle x = style();
        size->setValue(x.size);
        tracking->setValue(x.tracking.value_or(0));
        font->setSelection(x.fontName.value_or(QString()));
        weight->setSelected(x.isBold() ? 1 : 0);
        align->setSelected(int(x.alignment()));
        words->setSelected(x.reveals() ? 1 : 0);
    });
    s->add(captionColorRow(QStringLiteral("Text"), QStringLiteral("textformat"), std::nullopt, [](const CaptionStyle& x) { return x.textColor; },
                           nullptr, [](CaptionStyle& x, RGBA c) { x.textColor = c; }));
    s->add(captionColorRow(QStringLiteral("Word highlight"), QStringLiteral("highlighter"), st.highlight,
                           [](const CaptionStyle& x) { return x.highlightColor; }, [](CaptionStyle& x) { x.highlight = !x.highlight; },
                           [](CaptionStyle& x, RGBA c) { x.highlightColor = c; }));
    s->add(captionColorRow(QStringLiteral("Outline"), QStringLiteral("a.square"), st.outline, [](const CaptionStyle& x) { return x.outlineColor; },
                           [](CaptionStyle& x) { x.outline = !x.outline; }, [](CaptionStyle& x, RGBA c) { x.outlineColor = c; }));
    if (m.captionsWaiting()) {
        s->add(note(QStringLiteral("Listening for what's said in the captioned clips…")));
    } else if (const QString language = c_.transcripts().unsupportedLanguage(); !language.isEmpty()) {
        // Said, rather than captions made from the wrong language.
        auto* n = note(QStringLiteral("%1 speech can't be transcribed on this computer yet. You can choose the speech language in Settings › General.").arg(language));
        n->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::textDim().name()));
        s->add(n);
    }
    v->addWidget(s);

    // Shadow: the captions' drop shadow, as a title's, on or off with its eye. Folded until it's used.
    {
        const TextShadow sh = st.shadow.value_or(TextShadow{false});
        auto* ss = new InspectorSection(QStringLiteral("Shadow"), std::nullopt, true, st.showsShadow());
        ss->setMenu([this, has = st.shadow.has_value()](QMenu* menu) {
            addMenuAction(menu, QStringLiteral("Reset"), has ? std::function<void()>([this] { model().setCaptionStyle([](CaptionStyle& x) { x.shadow.reset(); }); }) : nullptr);
        });
        ss->setAccessory(new CaptionEye(sh.on, [this] {
            model().setCaptionStyle([](CaptionStyle& x) { TextShadow val = x.shadow.value_or(TextShadow{false}); val.on = !val.on; x.shadow = val; });
        }));
        auto set = [this](std::function<void(TextShadow&)> body) {
            model().setCaptionStyle([&](CaptionStyle& x) { TextShadow val = x.shadow.value_or(TextShadow()); val.on = true; body(val); x.shadow = val; }, true);
        };
        auto* box = new QWidget;
        auto* bv = new QVBoxLayout(box);
        bv->setContentsMargins(0, 0, 0, 0);
        bv->setSpacing(6);
        if (!sh.on) { auto* fx = new QGraphicsOpacityEffect(box); fx->setOpacity(0.5); box->setGraphicsEffect(fx); }
        auto* well = new ColorField(sh.color, [set, this](RGBA col) { set([&](TextShadow& x) { x.color = col; }); model().commitLive(); });
        bv->addWidget(labelledRow(RowIcon::symbol(QStringLiteral("paintpalette")), QStringLiteral("Color"), {well}, !sh.on));
        struct R { const char* icon; const char* label; double lo, hi; std::function<QString(double)> fmt;
                   std::function<double(const TextShadow&)> get; std::function<void(TextShadow&, double)> put; };
        const std::vector<R> rows = {
            {"circle.lefthalf.filled", "Opacity", 0, 100, [](double d) { return whole(d) + u'%'; },
             [](const TextShadow& x) { return x.opacity * 100; }, [](TextShadow& x, double d) { x.opacity = std::round(d) / 100; }},
            {"aqi.medium", "Blur", 0, 60, whole, [](const TextShadow& x) { return x.blur; }, [](TextShadow& x, double d) { x.blur = std::round(d); }},
            {"arrow.down", "Distance", 0, 60, whole, [](const TextShadow& x) { return x.distance; }, [](TextShadow& x, double d) { x.distance = std::round(d); }},
            {"angle", "Angle", 0, 360, [](double d) { return whole(d) + QChar(0x00B0); }, [](const TextShadow& x) { return x.angle.value_or(180); },
             [](TextShadow& x, double d) { const double a2 = std::round(d); x.angle = a2 == 180 ? std::nullopt : std::optional<double>(a2); }},
        };
        for (const R& r : rows) {
            const auto get = r.get;
            const auto put = r.put;
            auto* row = new ParamRow({RowIcon::symbol(QLatin1String(r.icon)), QLatin1String(r.label), get(sh), r.lo, r.hi, false, std::nullopt, r.fmt, done,
                                      [set, put](double val) { set([&](TextShadow& x) { put(x, val); }); }});
            bv->addWidget(row);
            onRefresh([row, style, get] { row->setValue(get(style().shadow.value_or(TextShadow()))); });
        }
        ss->add(box);
        v->addWidget(ss);
    }
    // Transform: where the captions sit, in pixels from where they start (low in the frame, at the margin when aligned
    // left or right), as a title's. Dragging them in the viewer does the same.
    {
        const double w = m.project().width, h = m.project().height;
        const double restX = CaptionStyle::restingAcross(st.alignment()), restY = CaptionStyle().y;
        const bool moved = st.x.has_value() || std::abs(st.y - restY) > 1e-6;
        auto* ts = new InspectorSection(QStringLiteral("Transform"), std::nullopt, true, moved);
        ts->setMenu([this, moved, restY](QMenu* menu) {
            addMenuAction(menu, QStringLiteral("Reset"), moved ? std::function<void()>([this, restY] { model().setCaptionStyle([restY](CaptionStyle& x) { x.x.reset(); x.y = restY; }); }) : nullptr);
        });
        auto* px = new ParamRow({RowIcon::symbol(QStringLiteral("arrow.left.and.right")), QStringLiteral("X"), (st.across() - restX) * w, -restX * w, (1 - restX) * w,
                                 false, std::nullopt, whole, done, [this, restX, w](double val) {
                                     const double r = std::round(val);
                                     model().setCaptionStyle([&](CaptionStyle& x) { x.x = r == 0 ? std::nullopt : std::optional<double>(restX + r / w); }, true);
                                 }});
        auto* py = new ParamRow({RowIcon::symbol(QStringLiteral("arrow.up.and.down")), QStringLiteral("Y"), (st.y - restY) * h, (0.1 - restY) * h, (0.95 - restY) * h,
                                 false, std::nullopt, whole, done, [this, restY, h](double val) {
                                     model().setCaptionStyle([&](CaptionStyle& x) { x.y = restY + std::round(val) / h; }, true);
                                 }});
        ts->add(px);
        ts->add(py);
        onRefresh([this, px, py, style, w, h, restY] {
            const CaptionStyle x = style();
            px->setValue((x.across() - CaptionStyle::restingAcross(x.alignment())) * w);
            py->setValue((x.y - restY) * h);
        });
        v->addWidget(ts);
    }
}

/// A caption colour: its well, and for a part that can be off (highlight, outline) an eye to turn it on.
QWidget* InspectorPanel::captionColorRow(const QString& label, const QString& icon, std::optional<bool> on,
                                         std::function<RGBA(const CaptionStyle&)> get, std::function<void(CaptionStyle&)> toggle,
                                         std::function<void(CaptionStyle&, RGBA)> set) {
    const CaptionStyle st = model().project().captions->style;
    auto* well = new ColorField(get(st), [this, set](RGBA c) { model().setCaptionStyle([&](CaptionStyle& x) { set(x, c); }, true, true); });
    well->setFixedWidth(44);
    std::vector<QWidget*> right;
    QWidget* row = nullptr;
    const bool off = on.has_value() && !*on;
    if (on && toggle) {
        auto* eye = new CaptionEye(*on, [this, toggle] { model().setCaptionStyle(toggle); });
        // An eye right after the name, to show or hide them (as Grade's beside its title).
        row = labelledRow(RowIcon::symbol(icon), label, {well}, off, -1, eye);
    } else {
        row = labelledRow(RowIcon::symbol(icon), label, {well}, off);
    }
    if (off) {
        auto* fx = new QGraphicsOpacityEffect(well);
        fx->setOpacity(0.4);
        well->setGraphicsEffect(fx);
    }
    onRefresh([this, well, get] { if (model().project().captions) well->setColor(get(model().project().captions->style)); });
    return row;
}

// MARK: Sequence

void InspectorPanel::sequenceSection(QVBoxLayout* v) {
    EditorModel& m = model();
    const Project& p = m.project();
    auto* frame = new InspectorSection(QStringLiteral("Frame"));
    auto* size = new MenuField(QStringLiteral("%1 × %2").arg(p.width).arg(p.height));
    for (const auto& [label, w, h] : kSizes) {
        const int ww = w, hh = h;
        size->menu()->addAction(label, this, [&m, ww, hh] { m.setSequence(ww, hh); });
    }
    frame->add(size);
    auto* fields = new FrameSizeFields(p.width, p.height, [&m](int w, int h) { m.setSequence(w, h); });
    frame->add(fields);
    v->addWidget(frame);
    auto* rate = new InspectorSection(QStringLiteral("Frame rate"));
    auto* fps = new MenuField(fpsLabel(p.fps));
    for (double r : EditorModel::frameRates()) fps->menu()->addAction(fpsLabel(r), this, [&m, r] { m.setFPS(r); });
    rate->add(fps);
    bool hasVideo = false;
    for (const auto& a : p.assets) if (a.kind == MediaKind::video) hasVideo = true;
    if (!p.settingsLocked && !hasVideo) rate->add(note(QStringLiteral("Matches the first video you import."), 10));
    v->addWidget(rate);
    // Folded unless opened (it stays as left): most work is SDR, and HDR is picked here on purpose. Folded, a dot says
    // the project is HDR.
    auto* range = new InspectorSection(QStringLiteral("Dynamic range"), std::nullopt, true, p.isHDR());
    auto* dyn = new MenuField(p.isHDR() ? QStringLiteral("HDR (HLG)") : QStringLiteral("SDR (Rec. 709)"));
    dyn->menu()->addAction(QStringLiteral("SDR (Rec. 709)"), this, [&m] { m.setHDR(false); });
    dyn->menu()->addAction(QStringLiteral("HDR (HLG)"), this, [&m] { m.setHDR(true); });
    range->add(dyn);
    range->add(note(p.isHDR() ? QStringLiteral("HDR footage keeps its bright highlights and exports as 10\u2011bit HEVC.")
                              : QStringLiteral("HDR footage is converted to SDR."), 10));
    v->addWidget(range);
    onRefresh([this, size, fields, fps] {
        const Project& q = model().project();
        size->setLabel(QStringLiteral("%1 × %2").arg(q.width).arg(q.height));
        fields->set(q.width, q.height);
        fps->setLabel(fpsLabel(q.fps));
    });
}

// MARK: Clips

void InspectorPanel::clipSections(QVBoxLayout* v, const std::vector<Clip>& clips) {
    EditorModel& m = model();
    IdSet ids;
    for (const auto& c : clips) ids.insert(c.id);
    std::vector<Clip> visual, audio, sourced;
    for (const auto& c : clips) {
        if (c.kind != ClipKind::audio) visual.push_back(c); else audio.push_back(c);
        if (c.playsSource()) sourced.push_back(c);
    }
    const bool offSpeed = !sourced.empty() && std::abs(sourced.front().speed - 1) > 0.001;
    const bool offGain = !audio.empty() && std::abs(audio.front().gainDB) > 0.001;

    // What a title or a solid is comes first: its words, or its colour.
    if (clips.size() == 1) {
        const Clip& c = clips.front();
        if (c.kind == ClipKind::text) textSection(v, c);
        if (c.kind == ClipKind::solid) {
            // Named for the clip, like Text; Fill is its colour, as a row like the others.
            auto* s = new InspectorSection(QStringLiteral("Solid"));
            const Uuid id = c.id;
            auto* well = new ColorField(c.color, [&m, id](RGBA col) {
                m.live([&](Project& p) { if (auto i = p.index(id)) p.clips[*i].color = col; });
            });
            s->add(labelledRow(RowIcon::symbol(QStringLiteral("paintbrush")), QStringLiteral("Fill"), {well}));
            onRefresh([this, well, id] { if (const Clip* x = findClip(model().project(), id)) well->setColor(x->color); });
            v->addWidget(s);
        }
    }

    if (!sourced.empty() || !audio.empty()) {
        const bool ramped = !sourced.empty() && sourced.front().isRamped();
        IdSet audioIDs;
        for (const auto& a : audio) audioIDs.insert(a.id);
        auto* s = new InspectorSection(QStringLiteral("Playback"), std::nullopt, false, offSpeed || ramped || offGain);
        // Copy takes the speed and the volume (from one clip and its sound); Paste gives each to the clips that have it.
        // Like the other sections: Reset puts the whole section back (speed, ramp and volume).
        {
            std::set<Uuid> groups;
            for (const auto& c : selected()) groups.insert(c.linkID.value_or(c.id));
            const bool single = groups.size() == 1;
            const std::optional<Clip> speedSource = sourced.empty() ? std::nullopt : std::optional<Clip>(sourced.front());
            const std::optional<Clip> volumeSource = audio.empty() ? std::nullopt : std::optional<Clip>(audio.front());
            IdSet speedIDs;
            for (const auto& c : sourced) speedIDs.insert(c.id);
            speedIDs = m.project().unlocked(speedIDs);
            const IdSet volumeIDs = m.project().unlocked(audioIDs);
            const bool resettable = offSpeed || ramped || offGain;
            s->setMenu([this, single, speedSource, volumeSource, speedIDs, volumeIDs, audioIDs, resettable](QMenu* menu) {
                EditorModel& em = model();
                addMenuAction(menu, QStringLiteral("Copy"), single ? std::function<void()>([&em, speedSource, volumeSource] {
                    if (speedSource) em.sectionCopies[QStringLiteral("Playback")] = *speedSource; else em.sectionCopies.erase(QStringLiteral("Playback"));
                    if (volumeSource) em.sectionCopies[QStringLiteral("Playback volume")] = *volumeSource; else em.sectionCopies.erase(QStringLiteral("Playback volume"));
                }) : nullptr);
                std::optional<Clip> speedFrom, volumeFrom;
                if (auto it = em.sectionCopies.find(QStringLiteral("Playback")); it != em.sectionCopies.end()) speedFrom = it->second;
                if (auto it = em.sectionCopies.find(QStringLiteral("Playback volume")); it != em.sectionCopies.end()) volumeFrom = it->second;
                const bool canPaste = (speedFrom && !speedIDs.empty()) || (volumeFrom && !volumeIDs.empty());
                addMenuAction(menu, QStringLiteral("Paste"), canPaste ? std::function<void()>([&em, speedFrom, volumeFrom, speedIDs, volumeIDs] {
                    const bool sticky = em.sticky();
                    const IdSet group = em.project().linked(speedIDs);
                    em.mutate([&](Project& p) {
                        if (speedFrom && !group.empty()) p.retime(group, sticky, [sp = speedFrom->speed](Clip& c) { c.speed = sp; c.ramp.reset(); });
                        if (volumeFrom) for (auto& c : p.clips) if (volumeIDs.count(c.id)) c.gainDB = volumeFrom->gainDB;
                    });
                }) : nullptr);
                menu->addSeparator();
                addMenuAction(menu, QStringLiteral("Reset"), resettable ? std::function<void()>([&em, audioIDs] { em.resetPlayback(audioIDs); }) : nullptr);
            });
        }
        if (!audio.empty()) {
            const Uuid first = audio.front().id;
            auto* vol = new ParamRow({RowIcon::symbol(QStringLiteral("speaker.wave.2")), QStringLiteral("Volume"), audio.front().gainDB, -60, 12,
                                      false, std::nullopt, [](double d) { return formatDB(d); },
                                      [this](bool b) { editing(b); if (!b) model().commitLive(); },
                                      [&m, audioIDs](double val) {
                                          m.live([&](Project& p) { for (auto& x : p.clips) if (audioIDs.count(x.id)) x.gainDB = std::round(val * 10) / 10; }, false);
                                      }});
            s->add(vol);
            onRefresh([this, vol, first] { if (const Clip* x = findClip(model().project(), first)) vol->setValue(x->gainDB); });
        }
        if (!sourced.empty()) {
            const Clip first = sourced.front();
            const Uuid fid = first.id;
            auto* ramp = new RampButton(ramped, ramped ? QStringLiteral("Remove the speed ramp") : QStringLiteral("Speed ramp: ease into and out of the speed"),
                                        [this, fid, ids] { if (const Clip* x = findClip(model().project(), fid)) toggleRamp(*x, ids); });
            auto* speed = new ParamRow({RowIcon::symbol(QStringLiteral("clock.arrow.circlepath")), QStringLiteral("Speed"), first.speed * 100, 10, 5000,
                                        true, std::nullopt, [](double d) { return whole(d) + u'%'; },
                                        [this](bool began) {
                                            editing(began);
                                            if (began) {
                                                speedOrigin_ = model().project().clips;
                                            } else {
                                                speedOrigin_.reset();
                                                model().commitLive();
                                            }
                                        },
                                        [this, ids](double d) { applySpeed(d / 100, ids); }, nullptr, ramp});
            s->add(speed);
            onRefresh([this, speed, fid] { if (const Clip* x = findClip(model().project(), fid)) speed->setValue(x->speed * 100); });
            // The ramp, while the clip has one (kept up mid-drag, even if a dot is pulled back out).
            if (ramped || rampOrigin_) {
                auto* graph = new SpeedRampGraph(first, m.project().fps);
                graph->onEditing = [this](bool began) {
                    model().setShowPlayheadTime(began);
                    editing(began);
                    if (began) {
                        rampOrigin_ = model().project().clips;
                    } else {
                        rampOrigin_.reset();
                        model().commitLive();
                        if (auto back = rampPlayhead_) {
                            rampPlayhead_.reset();
                            model().seek(*back);
                        }
                    }
                };
                graph->onChange = [this, ids, fid](const SpeedRampGraph::Shape& shape, std::optional<double> focus) {
                    if (!rampOrigin_) return;
                    const bool sticky = model().sticky();
                    const auto origin = *rampOrigin_;
                    model().live([&](Project& p) {
                        p.clips = origin;
                        p.setRamp(p.linked(ids), shape.mid, shape.p1, shape.p2, shape.p3, shape.p4, shape.start, shape.end, sticky);
                    }, false);
                    // The playhead and viewer follow the dot being dragged, to show the frame it's on (never while
                    // playing, which would stop playback).
                    if (focus && !model().isPlaying()) {
                        if (const Clip* c = findClip(model().project(), fid)) {
                            if (!rampPlayhead_) rampPlayhead_ = model().playhead();
                            model().scrub(SpeedRampGraph::time(*focus, *c));
                        }
                    }
                };
                graph->onSet = [this, ids](const SpeedRampGraph::Shape& shape) {
                    const bool sticky = model().sticky();
                    model().mutate([&](Project& p) {
                        p.setRamp(p.linked(ids), shape.mid, shape.p1, shape.p2, shape.p3, shape.p4, shape.start, shape.end, sticky);
                    });
                };
                s->add(graph);
                onRefresh([this, graph, fid] { if (const Clip* x = findClip(model().project(), fid)) graph->setClip(*x); });
            }
        }
        v->addWidget(s);
    }

    std::vector<Clip> movable;
    for (const auto& c : visual) if (c.isTransformable()) movable.push_back(c);
    if (!movable.empty()) transformSection(v, movable);
    else if (visual.size() == 1 && visual.front().kind == ClipKind::text) textTransformSection(v, visual.front());
    if (!visual.empty()) transitionSection(v, visual);
    if (!visual.empty()) fadeSection(v, audio.empty() ? QStringLiteral("Fade") : QStringLiteral("Video fade"), visual);
    if (!audio.empty()) fadeSection(v, visual.empty() ? QStringLiteral("Fade") : QStringLiteral("Audio fade"), audio);
    // Only footage is graded, once Grade is added: a title's or a solid's colour is set directly.
    std::vector<Clip> graded;
    for (const auto& c : visual) if ((c.kind == ClipKind::video || c.kind == ClipKind::image) && c.grade) graded.push_back(c);
    if (!graded.empty()) colorSection(v, graded);
    // Added effects, for pictures that can have them (a title has its own look).
    const bool pictures = !visual.empty() && std::all_of(visual.begin(), visual.end(), [](const Clip& c) { return c.isTransformable(); });
    if (pictures) {
        effectSections(v, visual);
        blendSection(v, visual);
    }
    if (!audio.empty()) voiceIsolationSection(v, audio);
    if (!audio.empty()) equalizerSection(v, audio);
}

/// The ramp button: on, a starter ramp (100%, easing into the speed in the middle of the clip, back to 100%;
/// a dip to 50% if the speed is 100%); off, the ramp goes and the speed stays.
void InspectorPanel::toggleRamp(const Clip& clip, const IdSet& ids) {
    EditorModel& m = model();
    const IdSet group = m.project().linked(ids);
    const bool sticky = m.sticky();
    if (clip.isRamped()) {
        m.mutate([&](Project& p) { p.retime(group, sticky, [](Clip& c) { c.ramp.reset(); }); });
    } else {
        const double mid = std::abs(clip.speed - 1) < 0.001 ? 0.5 : clip.speed;
        // A new ramp always starts as In (easing into the speed); the graph switches it to In/Out.
        const double p1 = 0.3, p2 = 0.6, p3 = 1.0, p4 = 1.0;
        m.mutate([&](Project& p) { p.setRamp(group, mid, p1, p2, p3, p4, 1, 1, sticky); });
    }
}

void InspectorPanel::applySpeed(double speed, const IdSet& ids) {
    EditorModel& m = model();
    if (!speedOrigin_) {
        m.setSpeed(speed);
        return;
    }
    // Always derive from the clips as they were when the drag began, so rounding never accumulates.
    const auto origin = *speedOrigin_;
    const bool sticky = m.sticky();
    m.live([&](Project& p) {
        p.clips = origin;
        p.setSpeed(p.linked(ids), speed, sticky);
    }, false);
}

void InspectorPanel::transformSection(QVBoxLayout* v, const std::vector<Clip>& clips) {
    EditorModel& m = model();
    IdSet ids;
    std::vector<Uuid> order;
    for (const auto& c : clips) { ids.insert(c.id); order.push_back(c.id); }
    const ClipTransform tf = clips.front().transform.value_or(ClipTransform());
    const double w = m.project().width, h = m.project().height;
    const Uuid fid = clips.front().id;
    const bool single = clips.size() == 1;
    auto live = [&m, ids](std::function<void(ClipTransform&)> body) {
        m.live([&](Project& p) {
            for (auto& x : p.clips) {
                if (!ids.count(x.id)) continue;
                ClipTransform t = x.transform.value_or(ClipTransform());
                body(t);
                if (t.isIdentity()) x.transform.reset(); else x.transform = t;
            }
        }, false);
    };
    auto done = [this](bool began) { editing(began); if (!began) model().commitLive(); };
    auto current = [this, fid] {
        const Clip* c = findClip(model().project(), fid);
        return c ? c->transform.value_or(ClipTransform()) : ClipTransform();
    };
    auto all = [&clips](auto has) { return std::all_of(clips.begin(), clips.end(), [&](const Clip& c) { return c.transform && has(*c.transform); }); };
    auto* s = new InspectorSection(QStringLiteral("Transform"), std::nullopt, true, !tf.isIdentity());
    s->setMenu(sectionMenu(QStringLiteral("Transform"), single ? std::optional<Clip>(clips.front()) : std::nullopt, clips,
                           [](Clip& t, const Clip& f) { t.transform = f.transform; }, true,
                           tf.isIdentity() ? std::function<void()>() : [&m, ids] {
                               m.mutate([&](Project& p) { for (auto& x : p.clips) if (ids.count(x.id)) x.transform.reset(); });
                           }, {}));
    // The graphs show while dragging the dots: the playhead and viewer follow, and go back after.
    auto graphEditing = [this](bool began) {
        model().setShowPlayheadTime(began);
        editing(began);
        if (!began) {
            model().commitLive();
            if (auto back = zoomPlayhead_) { zoomPlayhead_.reset(); model().seek(*back); }
        }
    };
    auto follow = [this](const Uuid& id, std::optional<double> focus) {
        if (!focus || model().isPlaying()) return;
        model().flushRebuild();
        if (!zoomPlayhead_) zoomPlayhead_ = model().playhead();
        if (const Clip* x = findClip(model().project(), id)) model().scrub(x->start + *focus);
    };

    // Scale, with the zoom's diamond.
    const bool zoomOn = all([](const ClipTransform& t) { return t.zoom.has_value(); });
    auto* zoomButton = new RampButton(zoomOn, zoomOn ? QStringLiteral("Remove the zoom") : QStringLiteral("Zoom: move between the full frame and this scale over the clip"),
                                      [&m, order] { m.toggleZoom(order); });
    auto* scale = new ParamRow({RowIcon::symbol(QStringLiteral("arrow.up.left.and.arrow.down.right")), QStringLiteral("Scale"), tf.scale * 100, 5, 1000,
                                // Whole numbers, so it fits beside the zoom button (a typed 128.4 is kept, shown as 128%).
                                true, 1.0, [](double d) { return QStringLiteral("%1%").arg(int(std::round(d))); },
                                [this, done, single, fid](bool began) {
                                    // Zooming: show the zoomed-in framing while its scale is set.
                                    if (began && single) model().showZoomed(fid);
                                    done(began);
                                },
                                [live](double val) {
                                    live([val](ClipTransform& t) {
                                        t.scale = std::clamp(std::round(val * 10) / 1000, ClipTransform::scaleMin, ClipTransform::scaleMax);
                                        t.clampOffsets();
                                    });
                                },
                                nullptr, zoomButton});
    s->add(scale);
    onRefresh([scale, current] { scale->setValue(current().scale * 100); });
    // The first zooming clip's graph; with several picked, a change goes to each of them at the same points in its
    // own length.
    const Clip* zc = nullptr;
    for (const auto& c : clips) if (c.transform && c.transform->zoom) { zc = &c; break; }
    if (zc) {
        const Clip c = *zc;
        IdSet zoomIDs;
        for (const auto& x : clips) if (x.transform && x.transform->zoom) zoomIDs.insert(x.id);
        const double cd = c.duration;
        auto apply = [zoomIDs, cd](const ZoomMove& z, std::optional<double> sc, Project& p) {
            for (auto& x : p.clips) {
                if (!zoomIDs.count(x.id)) continue;
                ClipTransform t = x.transform.value_or(ClipTransform());
                t.zoom = z.scaled(cd, x.duration);
                if (sc) { t.scale = *sc; t.clampOffsets(); }
                x.transform = t;
            }
        };
        auto* graph = new ZoomGraph(c, *c.transform->zoom, c.transform->scale, m.project().fps);
        graph->onEditing = graphEditing;
        graph->onChange = [&m, apply, follow, cid = c.id](const ZoomMove& z, double sc, std::optional<double> focus) {
            m.live([&](Project& p) { apply(z, sc, p); }, false);
            follow(cid, focus);
        };
        graph->onSet = [&m, apply](const ZoomMove& z) { m.mutate([&](Project& p) { apply(z, std::nullopt, p); }); };
        s->add(graph);
        onRefresh([this, graph, cid = c.id] {
            const Clip* x = findClip(model().project(), cid);
            if (x && x->transform && x->transform->zoom) graph->set(*x, *x->transform->zoom, x->transform->scale);
        });
    }

    // X and Y: where it frames when zoomed in (right and down positive), where it sits otherwise; each with a diamond
    // that animates it over the clip.
    const double sign = tf.fills() ? -1 : 1;
    const double reach = tf.axisReach();
    const auto at = tf.zoomedOffset();
    auto axisRows = [&](EditorModel::TransformAxis axis) {
        const bool isX = axis == EditorModel::TransformAxis::x;
        const double dim = isX ? w : h;
        const bool on = all([isX](const ClipTransform& t) { return isX ? t.xMove.has_value() : t.yMove.has_value(); });
        auto* button = new RampButton(on, isX ? (on ? QStringLiteral("Remove the X animation") : QStringLiteral("Animate X: pan across the frame over the clip"))
                                              : (on ? QStringLiteral("Remove the Y animation") : QStringLiteral("Animate Y: tilt across the frame over the clip")),
                                      [&m, axis, order] { m.toggleAxisMove(axis, order); });
        auto* row = new ParamRow({RowIcon::symbol(isX ? QStringLiteral("arrow.left.and.right") : QStringLiteral("arrow.up.and.down")), isX ? QStringLiteral("X") : QStringLiteral("Y"),
                                  sign * (isX ? at.first : at.second) * dim, -reach * dim, std::max(reach * dim, 0.001), false, 1.0,
                                  [](double d) { return QString::number(int(std::round(d))); },
                                  [this, done, single, fid, axis](bool began) {
                                      if (began && single) model().showAxisTarget(fid, axis);
                                      done(began);
                                  },
                                  [live, sign, dim, isX](double val) {
                                      live([&](ClipTransform& t) {
                                          const double raw = sign * (std::round(val) / dim);
                                          (isX ? t.x : t.y) = t.clampedAxis(raw);
                                      });
                                  },
                                  nullptr, button});
        s->add(row);
        onRefresh([row, current, sign, dim, isX] {
            const auto a = current().zoomedOffset();
            row->setValue(sign * (isX ? a.first : a.second) * dim);
        });
        const Clip* mc = nullptr;
        for (const auto& c : clips) if (c.transform && (isX ? c.transform->xMove : c.transform->yMove)) { mc = &c; break; }
        if (!mc) return;
        const Clip c = *mc;
        const ClipTransform ctf = *c.transform;
        IdSet moveIDs;
        for (const auto& x : clips) if (x.transform && (isX ? x.transform->xMove : x.transform->yMove)) moveIDs.insert(x.id);
        const double cd = c.duration;
        auto apply = [moveIDs, cd, isX](const AxisMove& mv, std::optional<double> target, Project& p) {
            for (auto& x : p.clips) {
                if (!moveIDs.count(x.id)) continue;
                ClipTransform t = x.transform.value_or(ClipTransform());
                AxisMove scaled = mv.scaled(cd, x.duration);
                scaled.from = t.clampedAxis(scaled.from);
                (isX ? t.xMove : t.yMove) = scaled;
                if (target) (isX ? t.x : t.y) = t.clampedAxis(*target);
                x.transform = t;
            }
        };
        const auto zo = ctf.zoomedOffset();
        auto* graph = new AxisGraph(c, *(isX ? ctf.xMove : ctf.yMove), isX ? zo.first : zo.second, ctf.axisReach(), dim,
                                    ctf.fills() ? -1 : 1, m.project().fps);
        graph->onEditing = graphEditing;
        graph->onChange = [&m, apply, follow, cid = c.id](const AxisMove& mv, double target, std::optional<double> focus) {
            m.live([&](Project& p) { apply(mv, target, p); }, false);
            follow(cid, focus);
        };
        graph->onSet = [&m, apply](const AxisMove& mv) { m.mutate([&](Project& p) { apply(mv, std::nullopt, p); }); };
        s->add(graph);
        onRefresh([this, graph, cid = c.id, isX] {
            const Clip* x = findClip(model().project(), cid);
            if (!x || !x->transform) return;
            const auto& mv = isX ? x->transform->xMove : x->transform->yMove;
            if (!mv) return;
            const auto o = x->transform->zoomedOffset();
            graph->set(*x, *mv, isX ? o.first : o.second, x->transform->axisReach(), x->transform->fills() ? -1 : 1);
        });
    };
    axisRows(EditorModel::TransformAxis::x);
    axisRows(EditorModel::TransformAxis::y);
    v->addWidget(s);
}

/// Transitions on the cuts either side of a clip: In blends from the clip before, Out into the clip after.
/// The cuts into and out of the picked clips. With several, a change goes to every such cut (the first one's
/// settings shown); a clip with nothing touching it on that side is passed over.
void InspectorPanel::transitionSection(QVBoxLayout* v, const std::vector<Clip>& clips) {
    const Project& p = model().project();
    // Into each picked clip (from the clip before it), and into the clip after each.
    std::vector<Cut> ins, outs;
    IdSet seen;
    bool marked = false;
    for (const auto& c : clips)
        if (const Clip* before = p.previousTouching(c)) { ins.push_back({c.id, before->id}); marked = marked || c.transitionIn; }
    for (const auto& c : clips)
        if (const Clip* after = p.nextTouching(c); after && seen.insert(after->id).second) { outs.push_back({after->id, c.id}); marked = marked || after->transitionIn; }
    if (!ins.empty() || !outs.empty()) {
        auto* s = new InspectorSection(QStringLiteral("Transitions"), std::nullopt, true, marked);
        if (!ins.empty()) transitionRows(s, QStringLiteral("In"), ins);
        if (!outs.empty()) transitionRows(s, QStringLiteral("Out"), outs);
        v->addWidget(s);
    } else if (clips.size() > 1) {
        auto* s = new InspectorSection(QStringLiteral("Transitions"), std::nullopt, true);
        s->add(note(QStringLiteral("None of these clips meet another on their track."), 10.5));
        v->addWidget(s);
    }
}

void InspectorPanel::transitionRows(InspectorSection* s, const QString& label, const std::vector<Cut>& cuts) {
    EditorModel& m = model();
    const Uuid into = cuts.front().into, from = cuts.front().from;
    const Clip* clip = findClip(m.project(), into);
    if (!clip) return;
    IdSet all;
    for (const auto& cut : cuts) all.insert(cut.into);
    const IdSet ids = m.project().unlocked(all);
    const std::optional<Transition> t = clip->transitionIn;
    auto* menu = new MenuField(t ? transitionKindLabel(t->kind) : QStringLiteral("None"), 26);
    menu->menu()->addAction(QStringLiteral("None"), this, [&m, ids] { m.setTransitions(ids, [](std::optional<Transition>& tr) { tr.reset(); }); });
    menu->menu()->addSeparator();
    for (auto kind : {TransitionKind::dissolve, TransitionKind::dipToBlack, TransitionKind::wipe}) {
        menu->menu()->addAction(transitionKindLabel(kind), this, [&m, ids, into, kind] {
            // The first's length for all, or each keeps its own if it has one.
            const Clip* x = findClip(m.project(), into);
            const std::optional<double> length = x && x->transitionIn ? std::optional<double>(x->transitionIn->duration) : std::nullopt;
            m.setTransitions(ids, [length, kind](std::optional<Transition>& tr) {
                Transition n = tr.value_or(Transition());
                if (length && !tr) n.duration = *length;
                n.kind = kind;
                tr = n;
            });
        });
    }
    s->add(labelledRow(RowIcon::symbol(label == QStringLiteral("In") ? QStringLiteral("arrow.right.to.line") : QStringLiteral("arrow.right.to.line.compact")),
                       label, {menu}, false, 52));
    onRefresh([this, menu, into] {
        const Clip* x = findClip(model().project(), into);
        if (x) menu->setLabel(x->transitionIn ? transitionKindLabel(x->transitionIn->kind) : QStringLiteral("None"));
    });
    if (!t) return;
    auto* length = new ParamRow({RowIcon::symbol(QStringLiteral("timer")), QStringLiteral("Length"), t->duration, 0.1, 5, false, std::nullopt, seconds2,
                                 [this, ids](bool b) {
                                     editing(b);
                                     if (b) return;
                                     model().commitLive();
                                     model().makeRoomForTransitions(ids);
                                 },
                                 [&m, ids](double val) {
                                     m.live([&](Project& p) {
                                         for (auto& x : p.clips) if (ids.count(x.id) && x.transitionIn) x.transitionIn->duration = std::round(val * 100) / 100;
                                     }, false);
                                 }});
    s->add(length);
    auto* shortened = note(QString(), 10, 26);
    s->add(shortened);
    onRefresh([this, length, shortened, into, from, cuts] {
        const Project& q = model().project();
        const Clip* x = findClip(q, into);
        const Clip* a = findClip(q, from);
        if (!x || !x->transitionIn || !a) { shortened->hide(); return; }
        length->setValue(x->transitionIn->duration);
        auto got = [&q](const Clip& f, const Clip& i) { const auto span = q.transitionSpan(f, i); return span ? span->end - span->start : 0.0; };
        if (cuts.size() > 1) {
            int shorter = 0;
            for (const auto& cut : cuts) {
                const Clip* ci = findClip(q, cut.into);
                const Clip* cf = findClip(q, cut.from);
                if (ci && cf && ci->transitionIn && got(*cf, *ci) < ci->transitionIn->duration - 0.01) ++shorter;
            }
            shortened->setText(QStringLiteral("%1 of these %2 shorter: no more media beyond the cut.").arg(shorter).arg(shorter == 1 ? QStringLiteral("is") : QStringLiteral("are")));
            shortened->setVisible(shorter > 0);
            return;
        }
        const double actual = got(*a, *x);
        if (actual < x->transitionIn->duration - 0.01) {
            shortened->setText(actual > 0 ? QString::asprintf("Shortened to %.2fs: no more media beyond the cut.", actual)
                                          : QStringLiteral("Needs media beyond the cut to blend; try Dip to Black."));
            shortened->show();
        } else {
            shortened->hide();
        }
    });
}

void InspectorPanel::fadeSection(QVBoxLayout* v, const QString& title, const std::vector<Clip>& clips) {
    EditorModel& m = model();
    IdSet ids;
    for (const auto& c : clips) ids.insert(c.id);
    const Clip& first = clips.front();
    const Uuid fid = first.id;
    const double maxFade = std::max(0.1, std::min(first.duration, 10.0));
    auto* s = new InspectorSection(title, std::nullopt, true, first.fadeIn > 0 || first.fadeOut > 0);
    s->setMenu(sectionMenu(title, clips.size() == 1 ? std::optional<Clip>(first) : std::nullopt, clips,
                           [](Clip& t, const Clip& f) {
                               // As long as it fits: a fade is never longer than its clip.
                               t.fadeIn = std::min(f.fadeIn, t.duration);
                               t.fadeOut = std::min(f.fadeOut, t.duration);
                               t.fadeInCurve = f.fadeInCurve;
                               t.fadeOutCurve = f.fadeOutCurve;
                           }, true,
                           first.fadeIn > 0 || first.fadeOut > 0 ? std::function<void()>([&m, ids] {
                               m.mutate([&](Project& p) { for (auto& x : p.clips) if (ids.count(x.id)) { x.fadeIn = 0; x.fadeOut = 0; } });
                           }) : std::function<void()>(), {}));
    auto* inCurve = new CurveMenu(first.inCurve(), true, first.fadeIn > 0, [&m, ids](FadeCurve curve) {
        m.mutate([&](Project& p) { for (auto& x : p.clips) if (ids.count(x.id)) x.fadeInCurve = curve; });
    });
    auto* outCurve = new CurveMenu(first.outCurve(), false, first.fadeOut > 0, [&m, ids](FadeCurve curve) {
        m.mutate([&](Project& p) { for (auto& x : p.clips) if (ids.count(x.id)) x.fadeOutCurve = curve; });
    });
    auto done = [this](bool b) { editing(b); if (!b) model().commitLive(); };
    auto* fin = new ParamRow({RowIcon::fadeIn(), QStringLiteral("Fade In"), first.fadeIn, 0, maxFade, false, std::nullopt, seconds2, done,
                              [&m, ids](double val) {
                                  m.live([&](Project& p) {
                                      for (auto& x : p.clips) if (ids.count(x.id)) x.fadeIn = std::min(p.snapFrame(val), x.duration - x.fadeOut);
                                  }, false);
                              }, inCurve});
    auto* fout = new ParamRow({RowIcon::fadeOut(), QStringLiteral("Fade Out"), first.fadeOut, 0, maxFade, false, std::nullopt, seconds2, done,
                               [&m, ids](double val) {
                                   m.live([&](Project& p) {
                                       for (auto& x : p.clips) if (ids.count(x.id)) x.fadeOut = std::min(p.snapFrame(val), x.duration - x.fadeIn);
                                   }, false);
                               }, outCurve});
    s->add(fin);
    s->add(fout);
    onRefresh([this, fin, fout, inCurve, outCurve, fid] {
        const Clip* x = findClip(model().project(), fid);
        if (!x) return;
        fin->setValue(x->fadeIn);
        fout->setValue(x->fadeOut);
        inCurve->set(x->inCurve(), x->fadeIn > 0);
        outCurve->set(x->outCurve(), x->fadeOut > 0);
    });
    v->addWidget(s);
}

void InspectorPanel::colorSection(QVBoxLayout* v, const std::vector<Clip>& clips) {
    EditorModel& m = model();
    IdSet ids;
    for (const auto& c : clips) ids.insert(c.id);
    const Uuid fid = clips.front().id;
    const ColorGrade grade = clips.front().grade.value_or(ColorGrade());
    auto apply = [ids](Project& p, const std::function<void(ColorGrade&)>& body) {
        for (auto& x : p.clips) {
            if (!ids.count(x.id)) continue;
            ColorGrade g = x.grade.value_or(ColorGrade());
            // Changing a grade that's off turns it on, so it isn't adjusted blind.
            g.off = false;
            body(g);
            // Kept even untouched: it's on the clip until it's removed.
            x.grade = g;
        }
    };
    auto live = [&m, apply](std::function<void(ColorGrade&)> body) { m.live([&](Project& p) { apply(p, body); }, false); };
    auto once = [&m, apply](std::function<void(ColorGrade&)> body) { m.mutate([&](Project& p) { apply(p, body); }); };
    auto done = [this](bool b) { editing(b); if (!b) model().commitLive(); };
    auto current = [this, fid] {
        const Clip* c = findClip(model().project(), fid);
        return c && c->grade ? *c->grade : ColorGrade();
    };
    auto* s = new InspectorSection(QStringLiteral("Grade"));
    s->setMenu(sectionMenu(QStringLiteral("Grade"), clips.size() == 1 ? std::optional<Clip>(clips.front()) : std::nullopt, clips,
                           [](Clip& t, const Clip& f) { if (f.grade) t.grade = f.grade; }, true,
                           grade.isNeutral() ? std::function<void()>() : [once] { once([](ColorGrade& g) { g = ColorGrade(); }); },
                           [&m, ids] { m.mutate([&](Project& p) { for (auto& x : p.clips) if (ids.count(x.id)) x.grade.reset(); }); }));
    bool off = false;
    for (const auto& c : clips) if (c.grade && c.grade->off) off = true;
    // The eye: the grade off (kept, but not shown or exported) or on again, for every picked clip that has one.
    s->setAccessory(new CaptionEye(!off, [&m, ids, off] {
        m.mutate([&](Project& p) {
            for (auto& x : p.clips) {
                if (!ids.count(x.id) || !x.grade) continue;
                x.grade->off = !off;
            }
        });
    }));

    auto* wheels = new QWidget;
    auto* wh = new QHBoxLayout(wheels);
    wh->setContentsMargins(0, 4, 0, 4);
    wh->setSpacing(0);
    struct W { const char* title; WheelPoint ColorGrade::*field; double ColorGrade::*level; };
    for (const W& wd : {W{"Shadows", &ColorGrade::shadows, &ColorGrade::shadowsLevel}, W{"Midtones", &ColorGrade::midtones, &ColorGrade::midtonesLevel},
                        W{"Highlights", &ColorGrade::highlights, &ColorGrade::highlightsLevel}}) {
        const auto field = wd.field;
        const auto level = wd.level;
        auto* wheel = new ColorWheel(QLatin1String(wd.title), grade.*field, grade.*level,
                                     [this, live, field](WheelPoint pt) {
                                         if (editing_ == 0) editing(true);
                                         live([&](ColorGrade& g) { g.*field = pt; });
                                     },
                                     [this, live, level](double val) {
                                         if (editing_ == 0) editing(true);
                                         live([&](ColorGrade& g) { g.*level = val; });
                                     },
                                     [this] { model().commitLive(); if (editing_ > 0) editing(false); });
        wh->addWidget(wheel, 1);
        onRefresh([wheel, current, field, level] { wheel->setPoint(current().*field); wheel->setLevel(current().*level); });
    }
    s->add(wheels);

    struct Row { const char* icon; const char* label; double lo, hi; std::function<QString(double)> format;
                 std::function<double(const ColorGrade&)> get; std::function<void(ColorGrade&, double)> set; };
    const std::vector<Row> rows = {
        {"sun.max", "Exposure", -2, 2, signed2, [](const ColorGrade& g) { return g.exposure; },
         [](ColorGrade& g, double val) { g.exposure = std::round(val * 100) / 100; }},
        {"circle.lefthalf.filled", "Contrast", -50, 50, whole, [](const ColorGrade& g) { return g.contrast; },
         [](ColorGrade& g, double val) { g.contrast = std::round(val); }},
        {"drop", "Saturate", -100, 100, whole, [](const ColorGrade& g) { return g.saturation; },
         [](ColorGrade& g, double val) { g.saturation = std::round(val); }},
        {"thermometer.medium", "Temp", -50, 50, whole, [](const ColorGrade& g) { return g.temperature; },
         [](ColorGrade& g, double val) { g.temperature = std::round(val); }},
        {"eyedropper", "Tint", -50, 50, whole, [](const ColorGrade& g) { return g.tint; }, [](ColorGrade& g, double val) { g.tint = std::round(val); }},
    };
    for (const Row& r : rows) {
        const auto set = r.set;
        const auto get = r.get;
        auto* row = new ParamRow({RowIcon::symbol(QLatin1String(r.icon)), QLatin1String(r.label), get(grade), r.lo, r.hi, false, std::nullopt, r.format,
                                  done, [live, set](double val) { live([&](ColorGrade& g) { set(g, val); }); }});
        s->add(row);
        onRefresh([row, current, get] { row->setValue(get(current())); });
    }

    auto* look = new MenuField(grade.lookLabel(), 26);
    look->menu()->addAction(QStringLiteral("None"), this, [once] { once([](ColorGrade& g) { g.look.reset(); }); });
    look->menu()->addSeparator();
    for (const auto& [name, recipe] : BuiltInLook::all()) {
        const QString n = name;
        look->menu()->addAction(n, this, [once, n] { once([&](ColorGrade& g) { g.look = n; }); });
    }
    look->menu()->addSeparator();
    look->menu()->addAction(QStringLiteral("Load .cube…"), this, [this, once] {
        if (auto path = chooseCube()) once([&](ColorGrade& g) { g.look = *path; });
    });
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("camera.filters")), QStringLiteral("Look"), {look}, false, 52));
    onRefresh([look, current] { look->setLabel(current().lookLabel()); });
    if (grade.look) {
        auto* intensity = new ParamRow({RowIcon::symbol(QStringLiteral("circle.dotted")), QStringLiteral("Intensity"), grade.lookIntensity * 100, 0, 100,
                                        false, std::nullopt, [](double d) { return whole(d) + u'%'; }, done,
                                        [live](double val) { live([&](ColorGrade& g) { g.lookIntensity = std::round(val) / 100; }); }});
        s->add(intensity);
        onRefresh([intensity, current] { intensity->setValue(current().lookIntensity * 100); });
    }
    v->addWidget(s);
}

std::optional<QString> InspectorPanel::chooseCube() {
    QFileDialog dlg(window());
    dlg.setNameFilter(QStringLiteral("Cube LUT (*.cube)"));
    dlg.setFileMode(QFileDialog::ExistingFile);
    dlg.setLabelText(QFileDialog::Accept, QStringLiteral("Load"));
    if (dlg.exec() != QDialog::Accepted || dlg.selectedFiles().isEmpty()) return std::nullopt;
    const QString path = dlg.selectedFiles().front();
    if (!GradeBaker::cubeFile(path)) {
        c_.setImportError(QStringLiteral("“%1” isn't a 3D .cube LUT this app can read.").arg(QFileInfo(path).fileName()));
        return std::nullopt;
    }
    return path;
}

void InspectorPanel::textSection(QVBoxLayout* v, const Clip& c) {
    EditorModel& m = model();
    const Uuid id = c.id;
    auto update = [&m, id](std::function<void(TextStyle&)> body) {
        m.live([&](Project& p) { if (auto i = p.index(id)) body(p.clips[*i].text); });
    };
    auto liveUpdate = [&m, id](std::function<void(TextStyle&)> body) {
        m.live([&](Project& p) { if (auto i = p.index(id)) body(p.clips[*i].text); }, false);
    };
    auto done = [this](bool b) { editing(b); if (!b) model().commitLive(); };
    auto* s = new InspectorSection(QStringLiteral("Text"));
    s->setMenu(sectionMenu(QStringLiteral("Text"), c, {c}, [](Clip& t, const Clip& f) {
        t.text.fontName = f.text.fontName; t.text.bold = f.text.bold; t.text.size = f.text.size; t.text.color = f.text.color;
        t.text.tracking = f.text.tracking;
    }, false, nullptr, nullptr));
    auto* edit = new QPlainTextEdit(c.text.string);
    edit->setFont(Theme::font(11.5));
    edit->setFixedHeight(68);
    edit->setFrameShape(QFrame::NoFrame);
    edit->setStyleSheet(QStringLiteral("QPlainTextEdit { background: %1; color: %2; border-radius: 8px; padding: 4px; }")
                            .arg(Theme::field().name(), Theme::text().name()));
    connect(edit, &QPlainTextEdit::textChanged, this, [edit, update] {
        const QString t = edit->toPlainText();
        update([&](TextStyle& x) { x.string = t; });
    });
    s->add(edit);
    // Rows like the rest of the Inspector: icon, name, then the control on the right.
    auto* font = new FontPicker(c.text.fontName, [update](const QString& family) { update([&](TextStyle& x) { x.fontName = family; }); });
    font->setFixedWidth(150);
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("textformat")), QStringLiteral("Font"), {font}));
    auto* weight = new Segments({QStringLiteral("Regular"), QStringLiteral("Bold")}, c.text.bold ? 1 : 0, [&m, id](int i) {
        m.mutate([&](Project& p) { if (auto j = p.index(id)) p.clips[*j].text.bold = i == 1; });
    });
    weight->setFixedWidth(150);
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("bold")), QStringLiteral("Weight"), {weight}));
    auto* size = new ParamRow({RowIcon::symbol(QStringLiteral("textformat.size")), QStringLiteral("Size"), c.text.size, 12, 600, true, std::nullopt, whole,
                               done, [update](double val) { update([&](TextStyle& x) { x.size = std::round(val); }); }});
    s->add(size);
    // To a tenth of a percent; ↑/↓ go by half a percent, Shift by five.
    auto trackingFormat = [](double val) {
        const double r = std::round(val * 10) / 10;
        return r == std::round(r) ? QString::number(qint64(r)) + u'%' : QString::asprintf("%.1f%%", r);
    };
    auto* tracking = new ParamRow({RowIcon::symbol(QStringLiteral("arrow.left.and.right")), QStringLiteral("Tracking"), c.text.tracking.value_or(0), -50, 100,
                                   false, 0.5, trackingFormat, done, [update](double val) {
                                       const double r = std::round(val * 10) / 10;
                                       update([&](TextStyle& x) { x.tracking = r == 0 ? std::nullopt : std::optional<double>(r); });
                                   }});
    s->add(tracking);
    auto* color = new ColorField(c.text.color, [update](RGBA col) { update([&](TextStyle& x) { x.color = col; }); });
    s->add(labelledRow(RowIcon::symbol(QStringLiteral("paintpalette")), QStringLiteral("Color"), {color}));
    onRefresh([this, edit, font, weight, color, size, tracking, id] {
        const Clip* x = findClip(model().project(), id);
        if (!x) return;
        if (!edit->hasFocus() && edit->toPlainText() != x->text.string) {
            QSignalBlocker b(edit);
            edit->setPlainText(x->text.string);
        }
        font->setSelection(x->text.fontName);
        weight->setSelected(x->text.bold ? 1 : 0);
        color->setColor(x->text.color);
        size->setValue(x->text.size);
        tracking->setValue(x->text.tracking.value_or(0));
    });
    v->addWidget(s);

    // Outline: on or off with its eye, its colour and how wide. Folded until it's used.
    {
        const TextOutline o = c.text.outline.value_or(TextOutline{false});
        auto set = [liveUpdate](std::function<void(TextOutline&)> body) {
            liveUpdate([&](TextStyle& x) {
                TextOutline val = x.outline.value_or(TextOutline());
                // Changing it turns it on.
                val.on = true;
                body(val);
                x.outline = val;
            });
        };
        auto* os = new InspectorSection(QStringLiteral("Outline"), std::nullopt, true, c.text.showsOutline());
        os->setMenu(sectionMenu(QStringLiteral("Outline"), c, {c}, [](Clip& t, const Clip& f) { t.text.outline = f.text.outline; }, false, nullptr, nullptr));
        os->setAccessory(new CaptionEye(o.on, [&m, id] {
            m.mutate([&](Project& p) {
                if (auto i = p.index(id)) {
                    TextOutline val = p.clips[*i].text.outline.value_or(TextOutline{false});
                    val.on = !val.on;
                    p.clips[*i].text.outline = val;
                }
            });
        }));
        auto* well = new ColorField(o.color, [set, this](RGBA col) { set([&](TextOutline& x) { x.color = col; }); model().commitLive(); });
        os->add(labelledRow(RowIcon::symbol(QStringLiteral("paintpalette")), QStringLiteral("Color"), {well}, !o.on));
        auto* width = new ParamRow({RowIcon::symbol(QStringLiteral("lineweight")), QStringLiteral("Width"), o.width, 1, 40, false, std::nullopt, whole, done,
                                    [set](double val) { set([&](TextOutline& x) { x.width = std::round(val); }); }});
        if (!o.on) { auto* fx = new QGraphicsOpacityEffect(width); fx->setOpacity(0.5); width->setGraphicsEffect(fx); }
        os->add(width);
        onRefresh([this, width, id] { if (const Clip* x = findClip(model().project(), id)) width->setValue(x->text.outline.value_or(TextOutline()).width); });
        v->addWidget(os);
    }
    // Shadow: on or off with its eye, its colour, how strong, how soft, how far and which way.
    {
        const TextShadow sh = c.text.shadow.value_or(TextShadow{false});
        auto set = [liveUpdate](std::function<void(TextShadow&)> body) {
            liveUpdate([&](TextStyle& x) {
                TextShadow val = x.shadow.value_or(TextShadow());
                val.on = true;
                body(val);
                x.shadow = val;
            });
        };
        auto* ss = new InspectorSection(QStringLiteral("Shadow"), std::nullopt, true, c.text.showsShadow());
        ss->setMenu(sectionMenu(QStringLiteral("Shadow"), c, {c}, [](Clip& t, const Clip& f) { t.text.shadow = f.text.shadow; }, false, nullptr, nullptr));
        ss->setAccessory(new CaptionEye(sh.on, [&m, id] {
            m.mutate([&](Project& p) {
                if (auto i = p.index(id)) {
                    TextShadow val = p.clips[*i].text.shadow.value_or(TextShadow{false});
                    val.on = !val.on;
                    p.clips[*i].text.shadow = val;
                }
            });
        }));
        auto* box = new QWidget;
        auto* bv = new QVBoxLayout(box);
        bv->setContentsMargins(0, 0, 0, 0);
        bv->setSpacing(6);
        if (!sh.on) { auto* fx = new QGraphicsOpacityEffect(box); fx->setOpacity(0.5); box->setGraphicsEffect(fx); }
        auto* well = new ColorField(sh.color, [set, this](RGBA col) { set([&](TextShadow& x) { x.color = col; }); model().commitLive(); });
        bv->addWidget(labelledRow(RowIcon::symbol(QStringLiteral("paintpalette")), QStringLiteral("Color"), {well}, !sh.on));
        auto current = [this, id] { const Clip* x = findClip(model().project(), id); return x ? x->text.shadow.value_or(TextShadow()) : TextShadow(); };
        struct R { const char* icon; const char* label; double lo, hi; std::function<QString(double)> fmt;
                   std::function<double(const TextShadow&)> get; std::function<void(TextShadow&, double)> put; };
        const std::vector<R> rows = {
            {"circle.lefthalf.filled", "Opacity", 0, 100, [](double d) { return whole(d) + u'%'; },
             [](const TextShadow& x) { return x.opacity * 100; }, [](TextShadow& x, double d) { x.opacity = std::round(d) / 100; }},
            {"aqi.medium", "Blur", 0, 60, whole, [](const TextShadow& x) { return x.blur; }, [](TextShadow& x, double d) { x.blur = std::round(d); }},
            {"arrow.down", "Distance", 0, 60, whole, [](const TextShadow& x) { return x.distance; }, [](TextShadow& x, double d) { x.distance = std::round(d); }},
            {"angle", "Angle", 0, 360, [](double d) { return whole(d) + QChar(0x00B0); }, [](const TextShadow& x) { return x.angle.value_or(180); },
             [](TextShadow& x, double d) { const double a = std::round(d); x.angle = a == 180 ? std::nullopt : std::optional<double>(a); }},
        };
        for (const R& r : rows) {
            const auto get = r.get;
            const auto put = r.put;
            auto* row = new ParamRow({RowIcon::symbol(QLatin1String(r.icon)), QLatin1String(r.label), get(sh), r.lo, r.hi, false, std::nullopt, r.fmt, done,
                                      [set, put](double val) { set([&](TextShadow& x) { put(x, val); }); }});
            if (QLatin1String(r.label) == QLatin1String("Angle")) row->setToolTip(QStringLiteral("Which way the shadow falls: 0° up, 90° right, 180° down"));
            bv->addWidget(row);
            onRefresh([row, current, get] { row->setValue(get(current())); });
        }
        ss->add(box);
        v->addWidget(ss);
    }
}

/// Position for a text clip, in frame pixels from the centre like other clips. No scale: the font size does
/// that and keeps the text sharp.
void InspectorPanel::textTransformSection(QVBoxLayout* v, const Clip& c) {
    EditorModel& m = model();
    const double w = m.project().width, h = m.project().height;
    const Uuid id = c.id;
    const bool centred = std::abs(c.text.x - 0.5) < 1e-6 && std::abs(c.text.y - 0.5) < 1e-6;
    auto update = [&m, id](std::function<void(TextStyle&)> body) {
        m.live([&](Project& p) { if (auto i = p.index(id)) body(p.clips[*i].text); }, false);
    };
    auto done = [this](bool b) { editing(b); if (!b) model().commitLive(); };
    auto* s = new InspectorSection(QStringLiteral("Transform"), std::nullopt, true, !centred);
    s->setMenu(sectionMenu(QStringLiteral("Title position"), c, {c}, [](Clip& t, const Clip& f) { t.text.x = f.text.x; t.text.y = f.text.y; }, true,
                           centred ? std::function<void()>() : [&m, id] {
                               m.mutate([&](Project& p) { if (auto i = p.index(id)) { p.clips[*i].text.x = 0.5; p.clips[*i].text.y = 0.5; } });
                           }, {}));
    auto* xr = new ParamRow({RowIcon::symbol(QStringLiteral("arrow.left.and.right")), QStringLiteral("X"), (c.text.x - 0.5) * w, -w / 2, w / 2, false,
                             std::nullopt, whole, done, [update, w](double val) { update([&](TextStyle& x) { x.x = 0.5 + std::round(val) / w; }); }});
    auto* yr = new ParamRow({RowIcon::symbol(QStringLiteral("arrow.up.and.down")), QStringLiteral("Y"), (c.text.y - 0.5) * h, -h / 2, h / 2, false,
                             std::nullopt, whole, done, [update, h](double val) { update([&](TextStyle& x) { x.y = 0.5 + std::round(val) / h; }); }});
    s->add(xr);
    s->add(yr);
    onRefresh([this, xr, yr, id, w, h] {
        if (const Clip* x = findClip(model().project(), id)) {
            xr->setValue((x->text.x - 0.5) * w);
            yr->setValue((x->text.y - 0.5) * h);
        }
    });
    v->addWidget(s);
}

} // namespace er
