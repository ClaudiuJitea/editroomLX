// InspectorView.swift's added effects (1.1.4–1.3.7): Hue/Saturation, Levels (with its graph), Grain, Mask, Green
// Screen, Drop Shadow and Blend on pictures; Voice Isolation and the Equalizer on sound. Each shows when any picked
// clip has it, shows the first one's values, and a change goes to every picked clip that has it. Each has the eye
// (on/off, the settings kept) and the ⋯ (Copy, Paste, Reset, Remove). The + adds what the picked clips lack, and
// pastes effects copied from another clip; the ⋮ is the clips' properties as a whole.
#include "InspectorGraphs.h"
#include "InspectorPanel.h"
#include "InspectorWidgets.h"
#include "Theme.h"
#include "Thumbnails.h"
#include "Controller.h"
#include "engine/Sound.h"
#include <QApplication>
#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QMenu>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTimer>
#include <QVBoxLayout>
#include <cmath>

namespace er {

namespace {

const Clip* clipOf(const Project& p, const Uuid& id) {
    auto i = p.index(id);
    return i ? &p.clips[*i] : nullptr;
}

QString whole(double v) { return QString::number(qint64(std::round(v))); }
QString percent(double v) { return whole(v) + u'%'; }
QString signedWhole(double v) {
    const qint64 n = qint64(std::round(v));
    return (n > 0 ? QStringLiteral("+") : QString()) + QString::number(n);
}

/// The rows of an effect that's off are shown faded (its settings kept, but not used).
QWidget* rowsBox(bool on, QVBoxLayout** inner) {
    auto* box = new QWidget;
    auto* v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(6);
    if (!on) {
        auto* fx = new QGraphicsOpacityEffect(box);
        fx->setOpacity(0.5);
        box->setGraphicsEffect(fx);
    }
    *inner = v;
    return box;
}

template <class T>
std::vector<Clip> having(const std::vector<Clip>& clips, std::optional<T> Clip::*field) {
    std::vector<Clip> out;
    for (const auto& c : clips) if (c.*field) out.push_back(c);
    return out;
}

IdSet idsOf(const std::vector<Clip>& clips) {
    IdSet ids;
    for (const auto& c : clips) ids.insert(c.id);
    return ids;
}

} // namespace

void InspectorPanel::liveEffect(const IdSet& ids, const std::function<void(Clip&)>& body) {
    model().live([&](Project& p) { for (auto& c : p.clips) if (ids.count(c.id)) body(c); }, false);
}

void InspectorPanel::effect(const IdSet& ids, const std::function<void(Clip&)>& body) {
    model().mutate([&](Project& p) { for (auto& c : p.clips) if (ids.count(c.id)) body(c); });
}

void InspectorPanel::discardFocus() {
    if (QWidget* w = QApplication::focusWidget(); w && isAncestorOf(w)) w->clearFocus();
}

void InspectorPanel::sectionMenu(InspectorSection* s, EditorModel::ClipSection section, const std::optional<Clip>& source, bool resettable,
                                 std::function<void()> reset, std::function<void()> remove, const std::optional<Clip>& sound) {
    auto letGo = [this](std::function<void()> run) -> std::function<void()> {
        if (!run) return {};
        return [this, run] { discardFocus(); run(); };
    };
    reset = letGo(std::move(reset));
    remove = letGo(std::move(remove));
    s->setMenu([this, section, source, sound, resettable, reset, remove](QMenu* menu) {
        EditorModel& m = model();
        // As the Mac's SectionActions: Copy and Paste name the section, then a divider, Reset and Remove Effect.
        const QString title = menu->title();
        const auto named = [&title](const QString& verb) { return title.isEmpty() ? verb : verb + u' ' + title; };
        addMenuAction(menu, named(QStringLiteral("Copy")), source ? std::function<void()>([&m, section, c = *source, sound] {
            m.copySection(section, c, sound ? &*sound : nullptr);
        }) : nullptr);
        addMenuAction(menu, named(QStringLiteral("Paste")), m.hasSectionCopy(section) ? std::function<void()>([&m, section] { m.pasteSection(section); }) : nullptr);
        if (resettable || remove) menu->addSeparator();
        if (resettable) addMenuAction(menu, QStringLiteral("Reset"), reset);
        if (remove) addMenuAction(menu, QStringLiteral("Remove Effect"), remove);
    }, remove);
}

std::optional<InspectorPanel::Paste> InspectorPanel::pasteAction(const std::vector<Clip>& clips) {
    using S = EditorModel::ClipSection;
    const auto section = model().pasteableSection();
    if (!section) return std::nullopt;
    bool hasSound = false, hasPicture = false, movable = false;
    for (const auto& c : clips) {
        (c.kind == ClipKind::audio ? hasSound : hasPicture) = true;
        if (c.isTransformable()) movable = true;
    }
    // The section's name as it's shown for what's picked.
    auto title = [hasSound, hasPicture](S s) {
        if (s == S::videoFade || s == S::audioFade) return hasSound && hasPicture ? EditorModel::sectionName(s) : QStringLiteral("Fade");
        return s == S::titlePosition ? QStringLiteral("Transform") : EditorModel::sectionName(s);
    };
    const QString name = *section == S::titlePosition && movable ? EditorModel::sectionName(*section) : title(*section);
    return Paste{*section, QStringLiteral("Paste ") + name, [this, section = *section, title] {
        discardFocus();
        QStringList opens;
        for (S s : model().pastedSections(section)) opens << title(s);
        for (const auto& t : opens) QSettings().setValue(QStringLiteral("inspector.collapsed.") + t, false);
        reveal_ = opens.value(0);
        shown_.clear();
        model().pasteSection(section);
    }};
}

QWidget* InspectorPanel::effectRow(const Uuid& fid, const IdSet& ids, const QString& icon, const QString& label, double lo, double hi,
                                   std::function<QString(double)> format, std::function<double(const Clip&)> get,
                                   std::function<void(Clip&, double)> set, std::optional<double> step) {
    const Clip* first = clipOf(model().project(), fid);
    auto done = [this](bool b) { editing(b); if (!b) model().commitLive(); };
    ParamRow::Spec spec{RowIcon::symbol(icon), label, first ? get(*first) : 0, lo, hi, false, step, format, done,
                        [this, ids, set](double v) { liveEffect(ids, [&](Clip& c) { set(c, v); }); }};
    // The longer names get the Mac's wider label (66).
    if (QFontMetrics(Theme::font(11.5)).horizontalAdvance(label) > rowLabelWidth()) spec.labelWidth = 66;
    auto* row = new ParamRow(spec);
    onRefresh([this, row, fid, get] { if (const Clip* c = clipOf(model().project(), fid)) row->setValue(get(*c)); });
    return row;
}

void InspectorPanel::effectSections(QVBoxLayout* v, const std::vector<Clip>& clips) {
    using R = HueSaturation::Range;
    // Hue/Saturation: the colours picked (Master, or a range of them) shifted.
    if (auto have = having(clips, &Clip::hueSaturation); !have.empty()) {
        const Clip c = have.front();
        const HueSaturation hs = *c.hueSaturation;
        const IdSet ids = idsOf(have);
        auto* s = new InspectorSection(QStringLiteral("Hue/Saturation"));
        sectionMenu(s, EditorModel::ClipSection::hueSaturation, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                    hs.isNeutral() ? std::function<void()>() : [this, ids] { effect(ids, [](Clip& x) { if (x.hueSaturation) x.hueSaturation->shifts.clear(); }); },
                    [this, ids] { effect(ids, [](Clip& x) { x.hueSaturation.reset(); }); });
        s->setAccessory(new CaptionEye(hs.on, [this, ids] { effect(ids, [](Clip& x) { if (x.hueSaturation) x.hueSaturation->on = !x.hueSaturation->on; }); }));
        QVBoxLayout* rows = nullptr;
        s->add(rowsBox(hs.on, &rows));
        auto* colors = new MenuField(HueSaturation::label(hueRange_), 26);
        for (R r : HueSaturation::allRanges) {
            const bool marked = r != R::master && !hs.shift(r).isZero();
            colors->menu()->addAction(HueSaturation::label(r) + (marked ? QStringLiteral("  •") : QString()), this, [this, r] {
                hueRange_ = r;
                QTimer::singleShot(0, this, [this] { rebuild(); });
            });
        }
        rows->addWidget(labelledRow(RowIcon::symbol(QStringLiteral("paintpalette")), QStringLiteral("Colors"), {colors}));
        const R range = hueRange_;
        auto hsGet = [range](double HueSaturation::Shift::*f) {
            return [range, f](const Clip& x) { return x.hueSaturation ? x.hueSaturation->shift(range).*f : 0.0; };
        };
        auto hsSet = [range](double HueSaturation::Shift::*f) {
            return [range, f](Clip& x, double v) {
                HueSaturation h = x.hueSaturation.value_or(HueSaturation());
                HueSaturation::Shift sh = h.shift(range);
                sh.*f = std::round(v);
                if (sh.isZero()) h.shifts.erase(range); else h.shifts[range] = sh;
                x.hueSaturation = h;
            };
        };
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("swatchpalette"), QStringLiteral("Hue"), -180, 180,
                                  [](double v) { return signedWhole(v) + QChar(0x00B0); }, hsGet(&HueSaturation::Shift::hue), hsSet(&HueSaturation::Shift::hue)));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("drop.halffull"), QStringLiteral("Saturation"), -100, 100, signedWhole,
                                  hsGet(&HueSaturation::Shift::saturation), hsSet(&HueSaturation::Shift::saturation)));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("sun.max"), QStringLiteral("Lightness"), -100, 100, signedWhole,
                                  hsGet(&HueSaturation::Shift::lightness), hsSet(&HueSaturation::Shift::lightness)));
        v->addWidget(s);
    }

    // Levels: black, the middle and white, on the graph and as numbers.
    if (auto have = having(clips, &Clip::levels); !have.empty()) {
        const Clip c = have.front();
        const LevelsAdjust lv = *c.levels;
        const IdSet ids = idsOf(have);
        auto* s = new InspectorSection(QStringLiteral("Levels"));
        sectionMenu(s, EditorModel::ClipSection::levels, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                    lv.isNeutral() ? std::function<void()>() : [this, ids] {
                                   effect(ids, [](Clip& x) { if (x.levels) { x.levels->black = 0; x.levels->white = 255; x.levels->midtones.reset(); } });
                               },
                    [this, ids] { effect(ids, [](Clip& x) { x.levels.reset(); }); });
        s->setAccessory(new CaptionEye(lv.on, [this, ids] { effect(ids, [](Clip& x) { if (x.levels) x.levels->on = !x.levels->on; }); }));
        QVBoxLayout* rows = nullptr;
        s->add(rowsBox(lv.on, &rows));
        const Uuid fid = c.id;
        auto* graph = new LevelsGraph(
            [this, ids](std::optional<double> black, std::optional<double> white) {
                if (editing_ == 0) editing(true);
                liveEffect(ids, [&](Clip& x) {
                    if (!x.levels) return;
                    const double top = x.levels->white, bottom = x.levels->black;
                    if (black) x.levels->black = std::min(*black, top - 1);
                    if (white) x.levels->white = std::max(*white, bottom + 1);
                });
            },
            [this, ids, fid](double at) {
                if (editing_ == 0) editing(true);
                // Read against the clip shown; every picked clip gets the same midtones.
                const Clip* f = clipOf(model().project(), fid);
                if (!f || !f->levels) return;
                const auto g = f->levels->midtonesAt(std::round(at));
                liveEffect(ids, [&](Clip& x) { if (x.levels) x.levels->midtones = g; });
            },
            [this] { model().commitLive(); if (editing_ > 0) editing(false); });
        rows->addWidget(graph);
        // The picture it's of: the clip's file at the playhead (or its middle, with the playhead elsewhere).
        auto loadBins = [this, graph, fid] {
            const Project& p = model().project();
            const Clip* f = clipOf(p, fid);
            if (!f || !f->assetID) return;
            const MediaAsset* a = p.asset(f->assetID);
            if (!a) return;
            const double ph = model().playhead();
            const double t = ph >= f->start && ph < f->end() ? ph : (f->start + f->end()) / 2;
            const double source = f->kind == ClipKind::image ? 0 : f->sourceTime(t);
            const QImage img = c_.thumbnails().get(*a, source, 240);
            if (!img.isNull()) graph->setBins(LevelsGraph::histogram(img));
        };
        loadBins();
        connect(&c_.thumbnails(), &Thumbnails::ready, graph, loadBins);
        connect(&model(), &EditorModel::playheadChanged, graph, loadBins);
        onRefresh([this, graph, fid] {
            if (const Clip* f = clipOf(model().project(), fid); f && f->levels) graph->set(f->levels->black, f->levels->white, f->levels->midPoint());
        });
        rows->addWidget(effectRow(fid, ids, QStringLiteral("circle.lefthalf.filled"), QStringLiteral("Black"), 0, 254, whole,
                                  [](const Clip& x) { return x.levels ? x.levels->black : 0.0; },
                                  [](Clip& x, double v) { if (x.levels) x.levels->black = std::min(std::round(v), x.levels->white - 1); }));
        // Where the middle line is, on the same 0...255 scale as Black and White: halfway leaves the midtones,
        // nearer black brightens them, nearer white darkens them. It keeps a little inside both.
        const auto [mlo, mhi] = lv.midRange();
        rows->addWidget(effectRow(fid, ids, QStringLiteral("circle.bottomhalf.filled"), QStringLiteral("Midtones"), mlo, mhi, whole,
                                  [](const Clip& x) { return x.levels ? x.levels->midPoint() : 127.5; },
                                  [this, fid](Clip& x, double v) {
                                      const Clip* f = clipOf(model().project(), fid);
                                      if (!x.levels || !f || !f->levels) return;
                                      x.levels->midtones = f->levels->midtonesAt(std::round(v));
                                  }));
        rows->addWidget(effectRow(fid, ids, QStringLiteral("sun.max"), QStringLiteral("White"), 1, 255, whole,
                                  [](const Clip& x) { return x.levels ? x.levels->white : 255.0; },
                                  [](Clip& x, double v) { if (x.levels) x.levels->white = std::max(std::round(v), x.levels->black + 1); }));
        v->addWidget(s);
    }

    // Grain.
    if (auto have = having(clips, &Clip::grain); !have.empty()) {
        const Clip c = have.front();
        const FilmGrain g = *c.grain;
        const IdSet ids = idsOf(have);
        FilmGrain fresh;
        fresh.on = g.on;
        auto* s = new InspectorSection(QStringLiteral("Grain"));
        sectionMenu(s, EditorModel::ClipSection::grain, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                    g == fresh ? std::function<void()>() : [this, ids, fresh] { effect(ids, [&](Clip& x) { x.grain = fresh; }); },
                    [this, ids] { effect(ids, [](Clip& x) { x.grain.reset(); }); });
        s->setAccessory(new CaptionEye(g.on, [this, ids] { effect(ids, [](Clip& x) { if (x.grain) x.grain->on = !x.grain->on; }); }));
        QVBoxLayout* rows = nullptr;
        s->add(rowsBox(g.on, &rows));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("circle.dotted"), QStringLiteral("Amount"), 0, 100, whole,
                                  [](const Clip& x) { return x.grain ? x.grain->amount : 0.0; }, [](Clip& x, double v) { if (x.grain) x.grain->amount = std::round(v); }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("circle.grid.2x2"), QStringLiteral("Size"), 0, 100, whole,
                                  [](const Clip& x) { return x.grain ? x.grain->size : 0.0; }, [](Clip& x, double v) { if (x.grain) x.grain->size = std::round(v); }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("aqi.high"), QStringLiteral("Roughness"), 0, 100, whole,
                                  [](const Clip& x) { return x.grain ? x.grain->roughness : 0.0; }, [](Clip& x, double v) { if (x.grain) x.grain->roughness = std::round(v); }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("paintpalette"), QStringLiteral("Chroma"), 0, 100, whole,
                                  [](const Clip& x) { return x.grain ? x.grain->colour() : 0.0; }, [](Clip& x, double v) { if (x.grain) x.grain->chroma = std::round(v); }));
        v->addWidget(s);
    }

    // Mask.
    if (auto have = having(clips, &Clip::mask); !have.empty()) {
        const Clip c = have.front();
        const ClipMask mk = *c.mask;
        const IdSet ids = idsOf(have);
        ClipMask fresh;
        fresh.on = mk.on;
        auto* s = new InspectorSection(QStringLiteral("Mask"));
        sectionMenu(s, EditorModel::ClipSection::mask, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                    mk == fresh ? std::function<void()>() : [this, ids, fresh] { effect(ids, [&](Clip& x) { x.mask = fresh; }); },
                    [this, ids] { effect(ids, [](Clip& x) { x.mask.reset(); }); });
        s->setAccessory(new CaptionEye(mk.on, [this, ids] { effect(ids, [](Clip& x) { if (x.mask) x.mask->on = !x.mask->on; }); }));
        QVBoxLayout* rows = nullptr;
        s->add(rowsBox(mk.on, &rows));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("square.dashed"), QStringLiteral("Corners"), 0, 100, percent,
                                  [](const Clip& x) { return x.mask ? x.mask->corners : 0.0; }, [](Clip& x, double v) { if (x.mask) x.mask->corners = std::round(v); }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("aqi.medium"), QStringLiteral("Feather"), 0, 200, whole,
                                  [](const Clip& x) { return x.mask ? x.mask->feather : 0.0; }, [](Clip& x, double v) { if (x.mask) x.mask->feather = std::round(v); }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("shadow"), QStringLiteral("Shadow"), 0, 100, whole,
                                  [](const Clip& x) { return x.mask ? x.mask->shadow.value_or(0) : 0.0; }, [](Clip& x, double v) { if (x.mask) x.mask->shadow = std::round(v); }));
        v->addWidget(s);
    }

    // Green Screen.
    if (auto have = having(clips, &Clip::greenScreen); !have.empty()) {
        const Clip c = have.front();
        const ChromaKey k = *c.greenScreen;
        const IdSet ids = idsOf(have);
        ChromaKey fresh;
        fresh.on = k.on;
        auto* s = new InspectorSection(QStringLiteral("Green Screen"));
        sectionMenu(s, EditorModel::ClipSection::greenScreen, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                    k == fresh ? std::function<void()>() : [this, ids, fresh] { effect(ids, [&](Clip& x) { x.greenScreen = fresh; }); },
                    [this, ids] { effect(ids, [](Clip& x) { x.greenScreen.reset(); }); });
        s->setAccessory(new CaptionEye(k.on, [this, ids] { effect(ids, [](Clip& x) { if (x.greenScreen) x.greenScreen->on = !x.greenScreen->on; }); }));
        QVBoxLayout* rows = nullptr;
        s->add(rowsBox(k.on, &rows));
        auto* screen = new Segments({QStringLiteral("Green"), QStringLiteral("Blue")}, k.blue ? 1 : 0,
                                    [this, ids](int i) { effect(ids, [i](Clip& x) { if (x.greenScreen) x.greenScreen->blue = i == 1; }); });
        rows->addWidget(labelledRow(RowIcon::symbol(QStringLiteral("rectangle.inset.filled")), QStringLiteral("Screen"), {screen}));
        onRefresh([this, screen, fid = c.id] { if (const Clip* f = clipOf(model().project(), fid); f && f->greenScreen) screen->setSelected(f->greenScreen->blue ? 1 : 0); });
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("slider.horizontal.3"), QStringLiteral("Amount"), 0, 100, whole,
                                  [](const Clip& x) { return x.greenScreen ? x.greenScreen->threshold : 0.0; },
                                  [](Clip& x, double v) { if (x.greenScreen) x.greenScreen->threshold = std::round(v); }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("aqi.medium"), QStringLiteral("Feather"), 0, 100, whole,
                                  [](const Clip& x) { return x.greenScreen ? x.greenScreen->feather : 0.0; },
                                  [](Clip& x, double v) { if (x.greenScreen) x.greenScreen->feather = std::round(v); }));
        v->addWidget(s);
    }

    // Drop Shadow.
    if (auto have = having(clips, &Clip::dropShadow); !have.empty()) {
        const Clip c = have.front();
        const TextShadow sh = *c.dropShadow;
        const IdSet ids = idsOf(have);
        auto* s = new InspectorSection(QStringLiteral("Drop Shadow"));
        sectionMenu(s, EditorModel::ClipSection::dropShadow, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, false,
                    {},
                    [this, ids] { effect(ids, [](Clip& x) { x.dropShadow.reset(); }); });
        s->setAccessory(new CaptionEye(sh.on, [this, ids] { effect(ids, [](Clip& x) { if (x.dropShadow) x.dropShadow->on = !x.dropShadow->on; }); }));
        QVBoxLayout* rows = nullptr;
        s->add(rowsBox(sh.on, &rows));
        auto* well = new ColorField(sh.color, [this, ids](RGBA col) { liveEffect(ids, [&](Clip& x) { if (x.dropShadow) x.dropShadow->color = col; }); model().commitLive(); });
        rows->addWidget(labelledRow(RowIcon::symbol(QStringLiteral("paintpalette")), QStringLiteral("Color"), {well}, !sh.on));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("circle.lefthalf.filled"), QStringLiteral("Opacity"), 0, 100, percent,
                                  [](const Clip& x) { return x.dropShadow ? x.dropShadow->opacity * 100 : 0.0; },
                                  [](Clip& x, double v) { if (x.dropShadow) x.dropShadow->opacity = std::round(v) / 100; }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("aqi.medium"), QStringLiteral("Blur"), 0, 120, whole,
                                  [](const Clip& x) { return x.dropShadow ? x.dropShadow->blur : 0.0; },
                                  [](Clip& x, double v) { if (x.dropShadow) x.dropShadow->blur = std::round(v); }));
        rows->addWidget(effectRow(c.id, ids, QStringLiteral("arrow.down"), QStringLiteral("Distance"), 0, 120, whole,
                                  [](const Clip& x) { return x.dropShadow ? x.dropShadow->distance : 0.0; },
                                  [](Clip& x, double v) { if (x.dropShadow) x.dropShadow->distance = std::round(v); }));
        auto* angle = effectRow(c.id, ids, QStringLiteral("angle"), QStringLiteral("Angle"), 0, 360, [](double v) { return whole(v) + QChar(0x00B0); },
                                [](const Clip& x) { return x.dropShadow ? x.dropShadow->angle.value_or(180) : 180.0; },
                                [](Clip& x, double v) {
                                    if (!x.dropShadow) return;
                                    const double a = std::round(v);
                                    x.dropShadow->angle = a == 180 ? std::nullopt : std::optional<double>(a);
                                });
        angle->setToolTip(QStringLiteral("Which way the shadow falls: 0° up, 90° right, 180° down"));
        rows->addWidget(angle);
        // A shadow shows on what's under the clip: full frame, there's nothing.
        const bool full = !c.mask && (!c.transform || (c.transform->scale >= 0.999 && !c.transform->zoom));
        if (full) rows->addWidget(note(QStringLiteral("Shows once the clip is smaller than the frame (Transform) or masked.")));
        v->addWidget(s);
    }
}

void InspectorPanel::blendSection(QVBoxLayout* v, const std::vector<Clip>& clips) {
    auto have = having(clips, &Clip::blend);
    if (have.empty()) return;
    const Clip c = have.front();
    const ClipBlend b = *c.blend;
    const IdSet ids = idsOf(have);
    ClipBlend fresh;
    fresh.on = b.on;
    auto* s = new InspectorSection(QStringLiteral("Blend"));
    sectionMenu(s, EditorModel::ClipSection::blend, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                b == fresh ? std::function<void()>() : [this, ids, fresh] { effect(ids, [&](Clip& x) { x.blend = fresh; }); },
                [this, ids] { effect(ids, [](Clip& x) { x.blend.reset(); }); });
    s->setAccessory(new CaptionEye(b.on, [this, ids] { effect(ids, [](Clip& x) { if (x.blend) x.blend->on = !x.blend->on; }); }));
    QVBoxLayout* rows = nullptr;
    s->add(rowsBox(b.on, &rows));
    // The mode: hovering one shows it in the viewer as a change not yet kept; picking it keeps it (one undo step).
    auto* mode = new MenuField(Blend::label(b.mode), 26);
    QMenu* menu = mode->menu();
    auto chosen = std::make_shared<bool>(false);
    bool firstGroup = true;
    for (const auto& group : Blend::groups()) {
        if (!firstGroup) menu->addSeparator();
        firstGroup = false;
        for (BlendMode bm : group) {
            QAction* a = menu->addAction(Blend::label(bm));
            a->setCheckable(true);
            a->setChecked(bm == b.mode);
            a->setData(int(bm));
            connect(a, &QAction::triggered, this, [this, ids, bm, chosen] {
                // The hovered mode is already showing: it's kept as it is, rather than put back and applied again.
                *chosen = true;
                liveEffect(ids, [bm](Clip& x) { if (x.blend) x.blend->mode = bm; });
                model().commitLive();
            });
        }
    }
    connect(menu, &QMenu::aboutToShow, this, [chosen] { *chosen = false; });
    connect(menu, &QMenu::hovered, this, [this, ids](QAction* a) {
        if (!a || !a->data().isValid()) return;
        const BlendMode bm = BlendMode(a->data().toInt());
        liveEffect(ids, [bm](Clip& x) { if (x.blend) x.blend->mode = bm; });
    });
    connect(menu, &QMenu::aboutToHide, this, [this, chosen] {
        // Closed without picking: the hovered mode goes. (Picking is told after the menu hides, so this waits a turn.)
        QTimer::singleShot(0, this, [this, chosen] { if (!*chosen) model().discardLive(); });
    });
    rows->addWidget(labelledRow(RowIcon::symbol(QStringLiteral("square.2.layers.3d")), QStringLiteral("Mode"), {mode}));
    onRefresh([this, mode, fid = c.id] { if (const Clip* f = clipOf(model().project(), fid); f && f->blend) mode->setLabel(Blend::label(f->blend->mode)); });
    rows->addWidget(effectRow(c.id, ids, QStringLiteral("circle.lefthalf.filled"), QStringLiteral("Opacity"), 0, 100, percent,
                              [](const Clip& x) { return x.blend ? x.blend->opacity : 100.0; },
                              [](Clip& x, double v) { if (x.blend) x.blend->opacity = std::round(v); }));
    v->addWidget(s);
}

void InspectorPanel::voiceIsolationSection(QVBoxLayout* v, const std::vector<Clip>& clips) {
    auto have = having(clips, &Clip::voiceIsolation);
    if (have.empty()) return;
    const Clip c = have.front();
    const VoiceIsolation e = *c.voiceIsolation;
    const IdSet ids = idsOf(have);
    VoiceIsolation fresh;
    fresh.on = e.on;
    auto* s = new InspectorSection(QStringLiteral("Voice Isolation"));
    sectionMenu(s, EditorModel::ClipSection::voiceIsolation, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                e == fresh ? std::function<void()>() : [this, ids, fresh] { effect(ids, [&](Clip& x) { x.voiceIsolation = fresh; }); },
                [this, ids] { effect(ids, [](Clip& x) { x.voiceIsolation.reset(); }); });
    s->setAccessory(new CaptionEye(e.on, [this, ids] { effect(ids, [](Clip& x) { if (x.voiceIsolation) x.voiceIsolation->on = !x.voiceIsolation->on; }); }));
    QVBoxLayout* rows = nullptr;
    s->add(rowsBox(e.on, &rows));
    rows->addWidget(effectRow(c.id, ids, QStringLiteral("waveform"), QStringLiteral("Amount"), 0, 100, percent,
                              [](const Clip& x) { return x.voiceIsolation ? x.voiceIsolation->amount : 0.0; },
                              [](Clip& x, double val) { if (x.voiceIsolation) x.voiceIsolation->amount = std::round(val); }));
    // While the files' sound is being split: a spinner and how far along, beside the title.
    std::set<Uuid> files;
    for (const auto& x : have) if (x.assetID) files.insert(c_.media().soundID(x));
    SoundStore* sound = &c_.sound();
    auto* status = new EnhanceStatus([sound, files]() -> std::optional<double> {
        double sum = 0;
        int n = 0;
        for (const auto& f : files) if (auto p = sound->isolationProgress(f)) { sum += *p; ++n; }
        if (n == 0) return std::nullopt;
        return sum / n;
    });
    s->setStatus(status);
    connect(sound, &SoundStore::isolationProgressed, status, [status, files](const QUuid& f) { if (files.count(f)) status->refresh(); });
    v->addWidget(s);
}

void InspectorPanel::equalizerSection(QVBoxLayout* v, const std::vector<Clip>& clips) {
    auto have = having(clips, &Clip::eq);
    if (have.empty()) return;
    const Clip c = have.front();
    const Equalizer e = *c.eq;
    const IdSet ids = idsOf(have);
    const bool flat = e.bass == 0 && e.mid == 0 && e.treble == 0 && !e.cutRumble;
    auto* s = new InspectorSection(QStringLiteral("Equalizer"));
    sectionMenu(s, EditorModel::ClipSection::equalizer, have.size() == 1 ? std::optional<Clip>(c) : std::nullopt, true,
                flat ? std::function<void()>() : [this, ids] { effect(ids, [](Clip& x) { x.eq = Equalizer(); }); },
                [this, ids] { effect(ids, [](Clip& x) { x.eq.reset(); }); });
    s->setAccessory(new CaptionEye(e.on, [this, ids] { effect(ids, [](Clip& x) { if (x.eq) x.eq->on = !x.eq->on; }); }));
    QVBoxLayout* rows = nullptr;
    s->add(rowsBox(e.on, &rows));
    auto label = [](const Equalizer& q) {
        const bool f = q.bass == 0 && q.mid == 0 && q.treble == 0 && !q.cutRumble;
        return q.preset() ? Equalizer::title(*q.preset()) : f ? QStringLiteral("Flat") : QStringLiteral("Custom");
    };
    auto* preset = new MenuField(label(e), 26);
    preset->menu()->addAction(QStringLiteral("Flat"), this, [this, ids] { effect(ids, [](Clip& x) { x.eq = Equalizer(); }); });
    preset->menu()->addSeparator();
    for (auto pr : Equalizer::allPresets)
        preset->menu()->addAction(Equalizer::title(pr), this, [this, ids, pr] { effect(ids, [pr](Clip& x) { x.eq = Equalizer::equalizer(pr); }); });
    rows->addWidget(preset);
    onRefresh([this, preset, label, fid = c.id] { if (const Clip* f = clipOf(model().project(), fid); f && f->eq) preset->setLabel(label(*f->eq)); });
    auto dbFormat = [](double val) { return val == 0 ? QStringLiteral("0 dB") : QString::asprintf("%+.1f dB", val); };
    struct B { const char* label; const char* icon; double Equalizer::*field; };
    for (const B& band : {B{"Bass", "speaker.wave.1", &Equalizer::bass}, B{"Mid", "speaker.wave.2", &Equalizer::mid}, B{"Treble", "speaker.wave.3", &Equalizer::treble}}) {
        const auto f = band.field;
        rows->addWidget(effectRow(c.id, ids, QLatin1String(band.icon), QLatin1String(band.label), Equalizer::dbMin, Equalizer::dbMax, dbFormat,
                                  [f](const Clip& x) { return x.eq ? (*x.eq).*f : 0.0; },
                                  [f](Clip& x, double val) { if (x.eq) (*x.eq).*f = std::round(val * 2) / 2; }, 0.5));
    }
    auto* cut = new Segments({QStringLiteral("Off"), QStringLiteral("On")}, e.cutRumble ? 1 : 0,
                             [this, ids](int i) { effect(ids, [i](Clip& x) { if (x.eq) x.eq->cutRumble = i == 1; }); });
    rows->addWidget(labelledRow(RowIcon::symbol(QStringLiteral("waveform.path.badge.minus")), QStringLiteral("Low cut"), {cut}));
    onRefresh([this, cut, fid = c.id] { if (const Clip* f = clipOf(model().project(), fid); f && f->eq) cut->setSelected(f->eq->cutRumble ? 1 : 0); });
    v->addWidget(s);
}

// MARK: + and ⋮

void InspectorPanel::fillAddEffect(QMenu* menu) {
    EditorModel& m = model();
    const auto clips = selected();
    if (clips.empty()) return;
    const IdSet ids = m.project().unlocked(idsOf(clips));
    std::vector<Clip> targets, footage, voices;
    for (const auto& c : clips) {
        if (!ids.count(c.id)) continue;
        if (c.kind == ClipKind::audio) voices.push_back(c);
        else if (c.isTransformable()) {
            targets.push_back(c);
            if (c.kind == ClipKind::video || c.kind == ClipKind::image) footage.push_back(c);
        }
    }
    // Adds on the clips `which` picks, as one step; the section added opens and is scrolled to.
    auto each = [this](const std::vector<Clip>& which, std::function<void(Clip&)> body, QStringList opens) -> std::function<void()> {
        const IdSet w = idsOf(which);
        return [this, w, body, opens] {
            for (const auto& t : opens) QSettings().setValue(QStringLiteral("inspector.collapsed.") + t, false);
            reveal_ = opens.value(0);
            effect(w, body);
        };
    };
    auto add = [&](const std::vector<Clip>& which, std::function<bool(const Clip&)> lacking, std::function<void(Clip&)> body,
                   const QString& title) -> std::function<void()> {
        std::vector<Clip> missing;
        for (const auto& c : which) if (lacking(c)) missing.push_back(c);
        return missing.empty() ? std::function<void()>() : each(missing, body, {title});
    };
    struct Item { QString title; std::function<void()> run; };
    const std::vector<Item> look = {
        {QStringLiteral("Grade"), add(footage, [](const Clip& c) { return !c.grade; }, [](Clip& c) { c.grade = ColorGrade(); }, QStringLiteral("Grade"))},
        {QStringLiteral("Hue/Saturation"), [&]() -> std::function<void()> {
             auto f = add(footage, [](const Clip& c) { return !c.hueSaturation; }, [](Clip& c) { c.hueSaturation = HueSaturation(); }, QStringLiteral("Hue/Saturation"));
             if (!f) return f;
             return [this, f] { hueRange_ = HueSaturation::Range::master; f(); };
         }()},
        {QStringLiteral("Levels"), add(footage, [](const Clip& c) { return !c.levels; }, [](Clip& c) { c.levels = LevelsAdjust(); }, QStringLiteral("Levels"))},
        {QStringLiteral("Grain"), add(targets, [](const Clip& c) { return !c.grain; }, [](Clip& c) { c.grain = FilmGrain(); }, QStringLiteral("Grain"))},
    };
    const std::vector<Item> layered = {
        {QStringLiteral("Mask"), add(targets, [](const Clip& c) { return !c.mask; }, [](Clip& c) { c.mask = ClipMask(); }, QStringLiteral("Mask"))},
        {QStringLiteral("Green Screen"), add(footage, [](const Clip& c) { return !c.greenScreen; }, [](Clip& c) { c.greenScreen = ChromaKey(); }, QStringLiteral("Green Screen"))},
        {QStringLiteral("Blend"), add(targets, [](const Clip& c) { return !c.blend; }, [](Clip& c) { c.blend = ClipBlend(); }, QStringLiteral("Blend"))},
    };
    const std::vector<Item> sound = {
        {QStringLiteral("Voice Isolation"), add(voices, [](const Clip& c) { return !c.voiceIsolation; }, [](Clip& c) { c.voiceIsolation = VoiceIsolation(); }, QStringLiteral("Voice Isolation"))},
        {QStringLiteral("Equalizer"), add(voices, [](const Clip& c) { return !c.eq; }, [](Clip& c) { c.eq = Equalizer(); }, QStringLiteral("Equalizer"))},
    };
    auto addGroup = [menu](const std::vector<Item>& items) {
        bool any = false;
        for (const auto& i : items) if (i.run) any = true;
        if (!any) return;
        if (!menu->isEmpty()) menu->addSeparator();
        for (const auto& i : items) if (i.run) addMenuAction(menu, i.title, i.run);
    };
    // Colour and grain, then the layered ones, then sound, then the paste that matches what was copied.
    addGroup(look);
    addGroup(layered);
    addGroup(sound);
    if (const auto paste = pasteAction(clips); paste && !menu->isEmpty() && EditorModel::isEffect(paste->section)) {
        menu->addSeparator();
        addMenuAction(menu, paste->title, paste->run);
    }
}

void InspectorPanel::fillProperties(QMenu* menu) {
    EditorModel& m = model();
    const auto clips = selected();
    if (clips.empty()) return;
    addMenuAction(menu, QStringLiteral("Copy Properties"), m.canCopyProperties() ? std::function<void()>([&m] { m.copyProperties(); }) : nullptr);
    // One Paste, for whatever was copied last.
    if (const auto paste = pasteAction(clips)) addMenuAction(menu, paste->title, paste->run);
    else addMenuAction(menu, QStringLiteral("Paste Properties"), m.canPasteProperties() ? std::function<void()>([&m] { m.pasteProperties(); }) : nullptr);
    menu->addSeparator();
    addMenuAction(menu, QStringLiteral("Reset All"), m.canResetProperties() ? std::function<void()>([&m] { m.resetProperties(); }) : nullptr);
    addMenuAction(menu, QStringLiteral("Remove All Effects"), m.canRemoveEffects() ? std::function<void()>([&m] { m.removeEffects(); }) : nullptr);
}

} // namespace er
