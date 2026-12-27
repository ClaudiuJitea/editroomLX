#include "RenderPlan.h"
#include <set>
#include "model/Codec.h"
#include "model/Json.h"
#include <QFont>
#include <QJsonArray>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QPainter>
#include <QPainterPath>
#include <cmath>
#include <list>

namespace er {

// MARK: PlanLayer (RenderLayer)

double PlanLayer::opacity(double t) const {
    double o = 1.0;
    // The clip's own fades; in the extra a transition shows, they hold their value at that end.
    const double ft = std::min(std::max(t, fadeStart), fadeEnd);
    if (fadeIn > 0) o = std::min(o, applyFadeCurve(inCurve, (ft - fadeStart) / fadeIn));
    if (fadeOut > 0) o = std::min(o, applyFadeCurve(outCurve, (fadeEnd - ft) / fadeOut));
    if (reveal && reveal->kind != TransitionKind::wipe) o *= reveal->progress(t);
    if (conceal) o *= 1 - conceal->progress(t);
    if (blend) o *= blend->opacity / 100;
    return std::max(0.0, std::min(1.0, o));
}

bool PlanLayer::occludesCanvas(double t, double o) const {
    // A blend mode shows what's under it, so that's still drawn.
    if (!fillsCanvas || o < 0.999 || mask || greenScreen || dropShadow || wipe(t) || (blend && blend->mode != BlendMode::normal)) return false;
    if (transform) {
        if (auto tf = transform->at(t - fadeStart)) {
            if (tf->scale < 1 - 1e-4) return false;
            const double margin = (tf->scale - 1) / 2;
            if (std::abs(tf->x) > margin + 1e-4 || std::abs(tf->y) > margin + 1e-4) return false;
        }
    }
    return true;
}

std::optional<double> PlanLayer::wipe(double t) const {
    if (!reveal || reveal->kind != TransitionKind::wipe || !(t < reveal->end)) return std::nullopt;
    const double p = reveal->progress(t);
    return p * p * (3 - 2 * p);
}

double PlanLayer::sourceTime(double t) const {
    if (!clock) return 0;
    const double s = clock->source(t - cutTolerance);
    return reversed ? length - s : s;
}

// MARK: Build

std::pair<int, int> CompositionBuilder::frameDuration(double fps) {
    const double rounded = std::round(fps);
    if (std::abs(fps - rounded) < 0.001) return {1, int(rounded)};
    // NTSC style rates: 23.976, 29.97, 59.94, 119.88
    return {1001, int(std::round(fps * 1.001)) * 1000};
}

// 60,000 ticks/s puts odd 23.976 and 119.88 frames between ticks. Every supported output frame is a whole number of
// 120,000ths of a second.
static constexpr long long videoTimescale = 120000;

long long CompositionBuilder::frameCount(double duration, double fps) {
    const auto [num, den] = frameDuration(fps);
    const long long end = std::llround(duration * double(videoTimescale)) * den, frame = videoTimescale * num;
    return end > 0 ? (end + frame - 1) / frame : 0;
}

namespace {
/// Saved edits use frame / display fps (e.g. 29.97), while frames are asked for at frame * 1001 / 30000. Resolve both
/// sides of a cut on the output clock.
struct VideoGrid {
    double fps;
    std::pair<int, int> frame;
    explicit VideoGrid(double f) : fps(f), frame(CompositionBuilder::frameDuration(f)) {}

    double boundary(double t) const {
        auto at = [&](double index) { return index * double(frame.first) / double(frame.second); };
        const double exact = at(std::round(t * double(frame.second) / double(frame.first)));
        // Include the same sliver describeFrame treats as the next layer.
        if (t >= exact - PlanLayer::cutTolerance && t <= exact + PlanLayer::cutTolerance) return exact;
        // The clocks drift farther apart on long timelines. Recognize edits snapped on the saved grid, leaving
        // intentional subframe cuts alone.
        const double index = std::round(t * fps);
        return std::abs(t - index / fps) <= 1.0 / 60000 ? at(index) : t;
    }

    Clip aligned(const Clip& clip) const {
        const double start = boundary(clip.start), end = boundary(clip.end());
        if (!(end > start)) return clip;
        Clip result = clip;
        result.start = start;
        result.duration = end - start;
        return result;
    }
};
} // namespace

std::pair<int, int> CompositionBuilder::previewSize(const Project& project) {
    const double w = project.width, h = project.height;
    const double s = std::min(1.0, 1920 / std::max(w, h));
    return {int(std::max(2.0, std::round(w * s / 2) * 2)), int(std::max(2.0, std::round(h * s / 2) * 2))};
}

static uint64_t fnv(const QByteArray& b, uint64_t h = 1469598103934665603ull) {
    for (char c : b) { h ^= uint8_t(c); h *= 1099511628211ull; }
    return h;
}

std::optional<RenderPlan> CompositionBuilder::build(const Project& project, const MediaInfo& media, const BuildOptions& o) {
    RenderPlan plan;
    plan.outW = o.renderW;
    plan.outH = o.renderH;
    // The sequence is laid out on the canvas, then the offset picks the output's window from it.
    double cw = o.renderW, ch = o.renderH;
    if (o.reframe && o.renderH > 0) {
        const double pa = project.aspect(), oa = double(o.renderW) / o.renderH;
        if (std::abs(pa - oa) > 0.001) {
            if (pa > oa) { cw = std::round(o.renderH * pa); ch = o.renderH; }
            else { cw = o.renderW; ch = std::round(o.renderW / pa); }
            const auto [cx, cy] = *o.reframe;
            plan.offsetX = std::min(std::max(0.0, cx * cw - o.renderW / 2.0), cw - o.renderW);
            // Core Image counts up from the bottom; LX keeps `top` (y down).
            plan.offsetY = std::min(std::max(0.0, cy * ch - o.renderH / 2.0), ch - o.renderH);
        }
    }
    plan.canvasW = int(cw);
    plan.canvasH = int(ch);
    const VideoGrid grid(project.fps);
    plan.duration = grid.boundary(project.duration());
    plan.fps = project.fps;
    if (!(plan.duration > 0)) return std::nullopt;

    const bool hasTransitions = std::any_of(project.clips.begin(), project.clips.end(), [](const Clip& c) { return c.transitionIn.has_value(); });
    const double tol = 0.5 / project.fps;
    const double canvasAspect = cw / ch;
    auto fills = [&](double w, double h) { return h > 0 && ch > 0 && std::abs((w / h) / canvasAspect - 1) < 0.005; };
    for (const auto& track : project.videoTracks) {
        if (track.hidden) continue; // a hidden track adds nothing to the picture
        std::vector<Clip> clips;
        for (const auto& c : project.clips) if (c.trackID == track.id) clips.push_back(grid.aligned(c));
        std::stable_sort(clips.begin(), clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        for (size_t index = 0; index < clips.size(); ++index) {
            const Clip& clip = clips[index];
            // Only clips that touch can share a transition: just those two are looked at.
            TransitionPlan tp;
            if (hasTransitions && clip.kind != ClipKind::audio) {
                const Clip* prev = index > 0 && clips[index - 1].kind != ClipKind::audio && std::abs(clips[index - 1].end() - clip.start) <= tol ? &clips[index - 1] : nullptr;
                const Clip* next = index + 1 < clips.size() && clips[index + 1].kind != ClipKind::audio && std::abs(clips[index + 1].start - clip.end()) <= tol ? &clips[index + 1] : nullptr;
                tp = project.transitionPlan(clip, prev, next);
            }
            PlanLayer L;
            L.start = clip.start - tp.leadIn;
            L.end = clip.end() + tp.tailOut;
            L.fadeStart = clip.start;
            L.fadeEnd = clip.end();
            L.reveal = tp.reveal;
            L.conceal = tp.conceal;
            L.fadeIn = clip.fadeIn;
            L.fadeOut = clip.fadeOut;
            L.inCurve = clip.inCurve();
            L.outCurve = clip.outCurve();
            if (clip.transform && !clip.transform->isIdentity()) L.transform = clip.transform;
            // Titles and sound have no effects.
            const bool effects = clip.kind == ClipKind::video || clip.kind == ClipKind::image || clip.kind == ClipKind::solid;
            if (effects) {
                if (clip.mask && clip.mask->on) L.mask = clip.mask;
                if (clip.greenScreen && clip.greenScreen->on) {
                    L.greenScreen = clip.greenScreen;
                    L.keyCube = std::make_shared<const std::vector<float>>(ClipEffectsMath::keyTable(*clip.greenScreen));
                }
                if (clip.grain && clip.grain->on && clip.grain->amount > 0) L.grain = clip.grain;
                if (clip.blend && clip.blend->on && !clip.blend->isNeutral()) L.blend = clip.blend;
                // The mask's own shadow (a Drop Shadow added before there was one is still drawn).
                if (L.mask) L.dropShadow = L.mask->dropShadow();
                if (!L.dropShadow && clip.dropShadow && clip.dropShadow->on) L.dropShadow = clip.dropShadow;
            }
            if (clip.kind == ClipKind::video || clip.kind == ClipKind::image) {
                auto table = ClipEffectsMath::adjustTable(clip.hueSaturation && clip.hueSaturation->on ? clip.hueSaturation : std::nullopt,
                                                          clip.levels && clip.levels->on ? clip.levels : std::nullopt);
                if (!table.empty()) L.adjustCube = std::make_shared<const std::vector<float>>(std::move(table));
            }
            switch (clip.kind) {
            case ClipKind::video: {
                if (!clip.assetID) continue;
                const MediaRuntime* rt = media.runtime(*clip.assetID);
                if (!rt) continue;
                Clip shown = clip;
                shown.start -= tp.leadIn;
                if (clip.playsBackwards()) {
                    // Read backwards from the file as it plays.
                    const MediaAsset* a = project.asset(clip.assetID);
                    if (!a) continue;
                    shown.sourceStart = clip.sourceTime(shown.start);
                    L.reversed = true;
                    L.length = a->duration;
                } else if (!clip.isFreeze()) {
                    shown.sourceStart = clip.sourceTime(shown.start);
                }
                L.kind = PlanLayer::Kind::video;
                L.asset = *clip.assetID;
                L.clock = SourceClock(shown);
                L.orientation = rt->orientation;
                // Apple Log with a .cube look made for Log keeps its Log image (MediaRuntime.color(for:)).
                L.color = SourceColors::isLog(rt->color) && clip.grade && clip.grade->keepsLog() ? SourceColor::standard : rt->color;
                if (SourceColors::isLog(L.color) && clip.grade && !clip.grade->off)
                    L.camera = {clip.grade->exposure, clip.grade->temperature, std::min(100.0, std::max(0.0, -clip.grade->highlightsLevel)) / 100};
                L.cube = GradeBaker::cube(clip.grade, SourceColors::isLog(L.color));
                L.hasAlpha = rt->hasAlpha;
                {
                    const MediaAsset* a = project.asset(clip.assetID);
                    L.fillsCanvas = !rt->hasAlpha && a && fills(a->width, a->height);
                }
                break;
            }
            case ClipKind::image: {
                if (!clip.assetID) continue;
                const MediaRuntime* rt = media.runtime(*clip.assetID);
                if (!rt || !rt->still) continue;
                L.kind = PlanLayer::Kind::image;
                L.still = rt->still;
                L.cube = GradeBaker::cube(clip.grade);
                L.hasAlpha = rt->hasAlpha;
                L.fillsCanvas = !rt->hasAlpha && fills(rt->still->displayWidth(), rt->still->displayHeight());
                break;
            }
            case ClipKind::solid:
                L.kind = PlanLayer::Kind::solid;
                L.rgba = clip.color;
                L.fillsCanvas = clip.color.a >= 0.999;
                break;
            case ClipKind::text: {
                auto img = TextRenderer::image(clip.text, plan.canvasW, plan.canvasH);
                if (!img) continue;
                L.kind = PlanLayer::Kind::text;
                L.text = img;
                break;
            }
            case ClipKind::audio: continue;
            }
            plan.layers.push_back(std::move(L));
        }
    }
    // Captions: read from what's said in the captioned clips, unless the caption track is hidden.
    if (project.captions && !project.captions->hidden) {
        auto blocks = CaptionLayout::blocks(project, [&](const Clip& c) { return media.transcript(c); });
        plan.captions = CaptionRenderer::layers(blocks, project.captions->style);
    }
    QByteArray key = codec::compactBytes(SavedDocument{1, project, {}});
    key += QByteArray::number(o.renderW) + 'x' + QByteArray::number(o.renderH);
    if (o.reframe) key += QByteArray::number(o.reframe->first, 'g', 17) + ',' + QByteArray::number(o.reframe->second, 'g', 17);
    if (o.upscale) key += "+up";
    if (project.isHDR()) key += o.hdrOutput ? "+hlg" : "+hdrview";
    // The file each item has open: reloaded from disk (a rotated copy saved over it), it's a new one, so the player
    // builds afresh instead of keeping what it made from the old file.
    {
        std::set<Uuid> seen;
        for (const auto& c : project.clips)
            if (c.assetID && seen.insert(*c.assetID).second) key += '#' + QByteArray::number(quintptr(media.runtime(*c.assetID)));
    }
    // HDR: put together in HDR. The upscaler works in Rec.709; an HDR export is resized as before.
    plan.hdr = !project.isHDR() ? ER_HDR_OFF : o.hdrOutput ? ER_HDR_HLG : ER_HDR_VIEW;
    plan.upscale = o.upscale && plan.hdr == ER_HDR_OFF;
    plan.signature = fnv(key);
    return plan;
}

// MARK: Frames

FrameJob describeFrame(const RenderPlan& plan, double time, const FrameProvider& frames) {
    FrameJob job;
    job.time = time;
    // Just inside the incoming layer at a cut; the sources are read at `time` itself (PlanLayer::sourceTime).
    const double t = time + PlanLayer::cutTolerance;
    const float W = float(plan.canvasW), H = float(plan.canvasH);
    std::map<uint64_t, int> sourceByKey;
    auto addSource = [&](const VideoFrame& f) -> int {
        if (auto it = sourceByKey.find(f.key); it != sourceByKey.end() && f.key) return it->second;
        cm::ErSource s{};
        s.format = f.format;
        s.width = f.width;
        s.height = f.height;
        s.offset0 = f.offset[0]; s.offset1 = f.offset[1]; s.offset2 = f.offset[2];
        s.stride0 = f.stride[0]; s.stride1 = f.stride[1];
        s.matrix = f.matrix;
        s.fullRange = f.fullRange ? 1 : 0;
        s.orientation = f.orientation;
        job.sources.push_back(s);
        job.pictures.push_back(f);
        const int i = int(job.sources.size()) - 1;
        if (f.key) sourceByKey[f.key] = i;
        return i;
    };
    auto addCube = [&](const std::shared_ptr<const std::vector<float>>& cube) -> int {
        if (!cube) return -1;
        for (const auto& [k, off] : job.cubeKeys) if (k == cube.get()) return off;
        const int off = int(job.cubes.size());
        job.cubes.insert(job.cubes.end(), cube->begin(), cube->end());
        job.cubeKeys.emplace_back(cube.get(), off);
        return off;
    };
    auto fit = [&](cm::ErLayer& L, int dw, int dh) {
        const float s = std::min(W / float(dw), H / float(dh));
        L.fitScale = s;
        L.fitX = (W - float(dw) * s) / 2;
        L.fitY = (H - float(dh) * s) / 2;
    };

    // What's showing, then everything under the topmost layer that covers the whole frame is skipped (not even decoded).
    std::vector<std::pair<size_t, double>> active;
    for (size_t index = 0; index < plan.layers.size(); ++index) {
        const PlanLayer& layer = plan.layers[index];
        if (!(t >= layer.start && t < layer.end)) continue;
        const double opacity = layer.opacity(t);
        if (opacity <= 0.001) continue;
        active.emplace_back(index, opacity);
    }
    size_t startAt = 0;
    for (size_t i = active.size(); i-- > 0;)
        if (plan.layers[active[i].first].occludesCanvas(t, active[i].second)) { startAt = i; break; }

    for (size_t ai = startAt; ai < active.size(); ++ai) {
        const size_t index = active[ai].first;
        const double opacity = active[ai].second;
        const PlanLayer& layer = plan.layers[index];
        cm::ErLayer L{};
        L.gradeCube = -1;
        L.colorCube = -1;
        L.keyCube = -1;
        L.adjustCube = -1;
        L.wipe = -1;
        L.scale = 1;
        // Where there's picture, before the transform: the whole frame unless said otherwise.
        L.picX0 = 0; L.picY0 = 0; L.picX1 = W; L.picY1 = H;
        switch (layer.kind) {
        case PlanLayer::Kind::video: {
            auto f = frames ? frames(int(index), layer, layer.sourceTime(t)) : std::nullopt;
            if (!f || !f->valid()) continue;
            VideoFrame pic = *f;
            pic.orientation = layer.orientation;
            L.kind = ER_LAYER_PICTURE;
            L.source = addSource(pic);
            fit(L, pic.displayWidth(), pic.displayHeight());
            // The upscaler makes opaque pictures: transparent footage gets the ordinary resize.
            L.upscale = plan.upscale && !layer.hasAlpha && L.fitScale > 1.01f ? 1 : 0;
            L.picX0 = L.fitX; L.picY0 = L.fitY;
            L.picX1 = L.fitX + float(pic.displayWidth()) * L.fitScale; L.picY1 = L.fitY + float(pic.displayHeight()) * L.fitScale;
            // After scaling, so a 4K source is converted at the output's size. An HDR project keeps HDR clips as they
            // are (HLG; PQ made HLG); SDR and Log (Rec.709 by now) go in at standard white.
            if (plan.hdr != ER_HDR_OFF && SourceColors::isHDR(layer.color)) {
                L.transfer = SourceColors::isPQ(layer.color) ? ER_TF_PQ : ER_TF_HLG;
            } else {
                L.colorCube = addCube(SourceColors::cube(layer.color, layer.camera));
                L.transfer = ER_TF_709;
            }
            break;
        }
        case PlanLayer::Kind::image:
            L.kind = ER_LAYER_PICTURE;
            L.source = addSource(*layer.still);
            fit(L, layer.still->displayWidth(), layer.still->displayHeight());
            L.picX0 = L.fitX; L.picY0 = L.fitY;
            L.picX1 = L.fitX + float(layer.still->displayWidth()) * L.fitScale; L.picY1 = L.fitY + float(layer.still->displayHeight()) * L.fitScale;
            L.transfer = ER_TF_SRGB;
            break;
        case PlanLayer::Kind::solid: {
            const RGBA& c = layer.rgba;
            L.kind = ER_LAYER_SOLID;
            L.r = float(c.r * c.a); L.g = float(c.g * c.a); L.b = float(c.b * c.a); L.a = float(c.a);
            // HDR: a solid's colour is SDR (sRGB), at standard white at most.
            L.transfer = ER_TF_SRGB;
            break;
        }
        case PlanLayer::Kind::text:
            L.kind = ER_LAYER_PIXMAP;
            L.source = addSource(layer.text->image);
            L.pixX = layer.text->x;
            L.pixY = layer.text->y;
            L.transfer = ER_TF_SRGB;
            break;
        }
        if (auto w = layer.wipe(t)) L.wipe = float(*w);
        if (layer.transform) {
            if (auto tf = layer.transform->at(t - layer.fadeStart)) {
                // Scale about the frame's centre, then offset (positive y is down, in both).
                L.scale = float(tf->scale);
                L.offsetX = float(tf->x * W);
                L.offsetY = float(tf->y * H);
            }
        }
        L.gradeCube = addCube(layer.cube);
        L.adjustCube = addCube(layer.adjustCube);
        L.keyCube = addCube(layer.keyCube);
        if (layer.mask) {
            // ClipEffects.shape: a rounded rectangle on the frame before the clip is moved (y down here).
            const ClipMask& m = *layer.mask;
            const double w = std::max(1.0, m.width * W), h = std::max(1.0, m.height * H);
            L.mask = m.keepOutside ? 2 : 1;
            L.maskX = float(m.x * W);
            L.maskY = float(m.y * H);
            L.maskHalfW = float(w / 2);
            L.maskHalfH = float(h / 2);
            const double a = m.rotation * M_PI / 180;
            L.maskCos = float(std::cos(a));
            L.maskSin = float(std::sin(a));
            L.maskRadius = float(std::min(w, h) / 2 * std::min(1.0, std::max(0.0, m.corners / 100)));
            L.maskSoft = float(m.feather * H / 1080);
        }
        if (layer.dropShadow) {
            const TextShadow& sh = *layer.dropShadow;
            const double k = H / 1080;
            const auto [dx, dy] = sh.offset(k);
            L.shadow = 1;
            L.shadowR = float(sh.color.r); L.shadowG = float(sh.color.g); L.shadowB = float(sh.color.b);
            L.shadowA = float(sh.opacity);
            L.shadowSigma = float(sh.blur * k / 2);
            L.shadowDX = float(dx);
            L.shadowDY = float(dy);
        }
        if (layer.grain) {
            // ClipEffects.grain's sizes and strengths; the pattern changes every 1/60 s.
            const FilmGrain& g = *layer.grain;
            const double k = H / 1080;
            const double amount = std::min(1.0, std::max(0.0, g.amount / 100));
            const double exact = (0.8 + std::min(1.0, std::max(0.0, g.size / 100)) * 0.8) * k;
            const double rough = std::min(1.0, std::max(0.0, g.roughness / 100));
            const double chroma = std::min(1.0, std::max(0.0, g.colour() / 100));
            const double even = 1 / std::max(0.5, std::sqrt((1 - rough) * (1 - rough) + rough * rough));
            const double gain = even * amount * 0.26 * std::min(1.0, exact);
            const quint64 h = quint64(std::max(0.0, std::floor(t * 60)));
            const quint64 base = ClipEffectsMath::scramble(h);
            L.grain = 1;
            L.grainCell = float(std::max(1.0, exact));
            L.grainGain = float(gain);
            L.grainRough = float(rough);
            L.grainChroma = float(chroma * gain * 0.8);
            L.grainSeed = int(uint32_t(ClipEffectsMath::scramble(base)));
            L.grainSeed2 = int(uint32_t(ClipEffectsMath::scramble(base ^ 0x5151)));
            L.grainSeed3 = int(uint32_t(ClipEffectsMath::scramble(base ^ 0x3131)));
        }
        if (layer.blend) L.blend = int(layer.blend->mode);
        L.opacity = opacity < 0.999 ? float(opacity) : 1.0f;
        job.layers.push_back(L);
    }
    const int canvasLayers = int(job.layers.size());
    for (const auto& c : plan.captions) {
        if (!(t >= c.start && t < c.end)) continue;
        auto img = CaptionRenderer::image(c.words, c.lit, c.style, plan.outW, plan.outH, c.shown);
        if (!img) continue;
        cm::ErLayer L{};
        L.kind = ER_LAYER_PIXMAP;
        L.source = addSource(img->image);
        L.pixX = img->x;
        L.pixY = img->y;
        L.opacity = 1;
        L.scale = 1;
        L.wipe = -1;
        L.gradeCube = -1;
        L.colorCube = -1;
        L.keyCube = -1;
        L.adjustCube = -1;
        L.transfer = ER_TF_SRGB;
        job.layers.push_back(L);
    }
    job.frame.hdr = plan.hdr;
    job.frame.canvasW = plan.canvasW;
    job.frame.canvasH = plan.canvasH;
    job.frame.outW = plan.outW;
    job.frame.outH = plan.outH;
    job.frame.offsetX = float(plan.offsetX);
    job.frame.offsetY = float(plan.offsetY);
    job.frame.layerCount = canvasLayers;
    job.frame.firstCaption = canvasLayers;
    job.frame.captionCount = int(job.layers.size()) - canvasLayers;
    return job;
}

// MARK: Text

namespace {

/// The font for "the system font" (an empty family): Inter, bundled, in place of SF Pro.
QString systemFamily() {
    static const QString family = [] {
        const QStringList fams = QFontDatabase::families();
        for (const char* f : {"Inter", "Inter Display", "Cantarell", "Noto Sans", "DejaVu Sans"})
            if (fams.contains(QLatin1String(f))) return QString::fromLatin1(f);
        return QFontDatabase::systemFont(QFontDatabase::GeneralFont).family();
    }();
    return family;
}

QImage pointImage(int w, int h) {
    QImage img(w, h, QImage::Format_RGBA8888_Premultiplied);
    img.fill(Qt::transparent);
    // 72 dpi, so a point is a pixel, as in a Core Graphics bitmap context.
    img.setDotsPerMeterX(int(std::round(72 / 0.0254)));
    img.setDotsPerMeterY(int(std::round(72 / 0.0254)));
    return img;
}

std::shared_ptr<Pixmap> toPixmap(const QImage& img, int x, int y) {
    auto p = std::make_shared<Pixmap>();
    const QImage c = img.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    std::vector<uint8_t> px(size_t(c.width()) * c.height() * 4);
    for (int row = 0; row < c.height(); ++row) std::memcpy(px.data() + size_t(row) * c.width() * 4, c.constScanLine(row), size_t(c.width()) * 4);
    p->image = VideoFrame::rgba(c.width(), c.height(), std::move(px));
    p->x = x;
    p->y = y;
    return p;
}

/// Lines of words laid out as AppKit does a paragraph: greedy word wrapping within `maxWidth` (each line's own
/// width kept, for its alignment). `spaceExtra` widens the spaces (the captions' kern); `letter` is the tracking
/// added after every character, which Qt draws but its metrics leave out.
struct Line { QStringList words; std::vector<double> x; double width = 0; };
std::vector<Line> layoutWords(const QString& text, const QFontMetricsF& fm, double maxWidth, double spaceExtra, double letter = 0) {
    std::vector<Line> lines;
    const double space = fm.horizontalAdvance(QLatin1Char(' ')) + spaceExtra + letter;
    for (const QString& para : text.split(u'\n')) {
        Line line;
        for (const QString& w : para.split(u' ', Qt::SkipEmptyParts)) {
            const double ww = fm.horizontalAdvance(w) + letter * w.size();
            const double at = line.words.isEmpty() ? 0 : line.width + space;
            if (!line.words.isEmpty() && at + ww > maxWidth) {
                lines.push_back(line);
                line = Line();
                line.words << w;
                line.x.push_back(0);
                line.width = ww;
                continue;
            }
            line.words << w;
            line.x.push_back(at);
            line.width = at + ww;
        }
        lines.push_back(line);
    }
    return lines;
}

double widest(const std::vector<Line>& lines) {
    double w = 0;
    for (const auto& l : lines) w = std::max(w, l.width);
    return w;
}

/// A separable Gaussian blur of an alpha plane (σ in pixels), in place.
void blurAlpha(std::vector<float>& a, int w, int h, double sigma) {
    if (sigma < 0.3) return;
    const int r = std::max(1, int(std::ceil(sigma * 3)));
    std::vector<float> k(size_t(2 * r + 1));
    float sum = 0;
    for (int i = -r; i <= r; ++i) sum += k[size_t(i + r)] = float(std::exp(-0.5 * i * i / (sigma * sigma)));
    for (float& v : k) v /= sum;
    std::vector<float> tmp(a.size());
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float s = 0;
            for (int i = -r; i <= r; ++i) { const int xx = x + i; if (xx >= 0 && xx < w) s += a[size_t(y) * w + xx] * k[size_t(i + r)]; }
            tmp[size_t(y) * w + x] = s;
        }
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            float s = 0;
            for (int i = -r; i <= r; ++i) { const int yy = y + i; if (yy >= 0 && yy < h) s += tmp[size_t(yy) * w + x] * k[size_t(i + r)]; }
            a[size_t(y) * w + x] = s;
        }
}

/// Core Graphics' shadow under what's drawn (one shadow for the letters and their outline together): its alpha,
/// in the shadow's colour at its opacity, softened (CG's blur is about 2σ) and moved, then the drawing over it.
QImage withShadow(const QImage& drawn, const TextShadow& shadow, double k) {
    const QImage src = drawn.convertToFormat(QImage::Format_RGBA8888_Premultiplied);
    const int w = src.width(), h = src.height();
    std::vector<float> a(size_t(w) * h);
    for (int y = 0; y < h; ++y) {
        const uchar* row = src.constScanLine(y);
        for (int x = 0; x < w; ++x) a[size_t(y) * w + x] = row[x * 4 + 3] / 255.0f;
    }
    blurAlpha(a, w, h, shadow.blur * k / 2);
    const auto [dx, dy] = shadow.offset(k);
    const int ox = int(std::lround(dx)), oy = int(std::lround(dy));
    QImage out = pointImage(w, h);
    const double op = std::min(1.0, std::max(0.0, shadow.opacity));
    for (int y = 0; y < h; ++y) {
        uchar* row = out.scanLine(y);
        const uchar* top = src.constScanLine(y);
        for (int x = 0; x < w; ++x) {
            const int sx = x - ox, sy = y - oy;
            const float sa = sx >= 0 && sy >= 0 && sx < w && sy < h ? a[size_t(sy) * w + sx] * float(op) * float(shadow.color.a) : 0.0f;
            const float ta = top[x * 4 + 3] / 255.0f;
            const float sh[3] = {float(shadow.color.r) * sa, float(shadow.color.g) * sa, float(shadow.color.b) * sa};
            for (int c = 0; c < 3; ++c) row[x * 4 + c] = uchar(std::clamp(std::lround(top[x * 4 + c] + sh[c] * 255.0f * (1 - ta)), 0L, 255L));
            row[x * 4 + 3] = uchar(std::clamp(std::lround((ta + sa * (1 - ta)) * 255.0f), 0L, 255L));
        }
    }
    return out;
}

QColor qcolor(const RGBA& c) { return QColor::fromRgbF(float(c.r), float(c.g), float(c.b), float(c.a)); }

struct TextKey {
    QByteArray style;
    int w, h;
    bool operator==(const TextKey& o) const { return style == o.style && w == o.w && h == o.h; }
};
size_t qHash(const TextKey& k, size_t seed = 0) { return ::qHash(k.style, seed) ^ size_t(k.w * 31 + k.h); }

QMutex textLock;
QHash<TextKey, std::shared_ptr<const Pixmap>> textCache;
/// Drawn captions, oldest first out once they hold more than 48 MB of pictures (CaptionRenderer's limit).
QHash<TextKey, std::shared_ptr<const Pixmap>> captionCache;
std::list<TextKey> captionOrder;
size_t captionBytes = 0;
constexpr size_t captionLimit = size_t(48) << 20;

QByteArray styleKey(const QJsonObject& o) { return json::write(o, false); }

} // namespace

std::shared_ptr<const Pixmap> TextRenderer::image(const TextStyle& style, int W, int H) {
    if (style.string.isEmpty() || W <= 0 || H <= 0) return nullptr;
    const TextKey key{styleKey(codec::encode(style)), W, H};
    {
        QMutexLocker l(&textLock);
        if (auto hit = textCache.value(key)) return hit;
    }
    const double pt = style.size * H / 1080.0;
    QFont font(style.fontName.isEmpty() ? systemFamily() : style.fontName);
    font.setPointSizeF(pt);
    font.setWeight(style.bold ? QFont::Bold : QFont::Normal);
    // Space between letters, on top of the font's kerning.
    const double letter = style.tracking ? *style.tracking / 100 * pt : 0;
    if (letter != 0) font.setLetterSpacing(QFont::AbsoluteSpacing, letter);
    // Metrics at 72 dpi (points are pixels).
    QImage probe = pointImage(1, 1);
    const QFontMetricsF fm(font, &probe);
    const auto lines = layoutWords(style.string, fm, W * 0.94, 0, letter);
    const double tw = widest(lines);
    const double lh = fm.lineSpacing();
    const double th = lh * lines.size();
    // Sizes given for a 1080-pixel-tall frame, at this one's size; room for the outline and the shadow.
    const double k = H / 1080.0;
    const double outlineW = style.showsOutline() ? style.outline->width * k : 0;
    const double shadowReach = style.showsShadow() ? (style.shadow->blur * 1.5 + style.shadow->distance) * k : 0;
    const double pad = std::ceil(pt * 0.25 + outlineW + shadowReach);
    const int w = int(std::ceil(tw) + pad * 2), h = int(std::ceil(th) + pad * 2);
    if (w <= 0 || h <= 0 || w >= 16384 || h >= 16384) return nullptr;
    QImage img = pointImage(w, h);
    {
        QPainter p(&img);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        p.setFont(font);
        const double boxW = std::ceil(tw);
        QPainterPath all;
        for (size_t i = 0; i < lines.size(); ++i) {
            const double left = pad + (boxW - lines[i].width) / 2;
            const double base = pad + lh * i + fm.ascent();
            for (qsizetype n = 0; n < lines[i].words.size(); ++n)
                all.addText(QPointF(left + lines[i].x[size_t(n)], base), font, lines[i].words[n]);
        }
        if (outlineW > 0) {
            // A stroke centred on the letters' edge, drawn under them: what shows outside is half its width.
            p.strokePath(all, QPen(qcolor(style.outline->color), outlineW * 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        }
        p.setPen(qcolor(style.color));
        for (size_t i = 0; i < lines.size(); ++i) {
            const double left = pad + (boxW - lines[i].width) / 2;
            const double base = pad + lh * i + fm.ascent();
            for (qsizetype n = 0; n < lines[i].words.size(); ++n)
                p.drawText(QPointF(left + lines[i].x[size_t(n)], base), lines[i].words[n]);
        }
    }
    if (style.showsShadow()) img = withShadow(img, *style.shadow, k);
    const double cx = style.x * W;
    const double cyUp = (1 - style.y) * H;
    const int x = int(std::round(cx - w / 2.0));
    const int yUp = int(std::round(cyUp - h / 2.0));
    auto pix = toPixmap(img, x, H - (yUp + h));
    QMutexLocker l(&textLock);
    if (textCache.size() > 64) textCache.clear();
    textCache.insert(key, pix);
    return pix;
}

std::vector<CaptionPlanLayer> CaptionRenderer::layers(const std::vector<CaptionBlock>& blocks, const CaptionStyle& style) {
    std::vector<CaptionPlanLayer> out;
    for (const auto& b : blocks) {
        QStringList words;
        for (const auto& w : b.words) words << w.text;
        if (!(style.highlight || style.reveals()) || words.size() <= 1) {
            out.push_back({b.start, b.end, words, style.highlight ? std::optional<int>(0) : std::nullopt, style, std::nullopt});
            continue;
        }
        for (size_t i = 0; i < b.words.size(); ++i) {
            // Never past the caption's own end: one cut short by the next would show under it.
            const double start = std::min(i == 0 ? b.start : b.words[i].start, b.end);
            const double end = std::min(i + 1 < b.words.size() ? b.words[i + 1].start : b.end, b.end);
            if (!(end > start)) continue;
            out.push_back({start, end, words, style.highlight ? std::optional<int>(int(i)) : std::nullopt, style,
                           style.reveals() && int(i) + 1 < words.size() ? std::optional<int>(int(i) + 1) : std::nullopt});
        }
    }
    return out;
}

std::shared_ptr<const Pixmap> CaptionRenderer::image(const QStringList& words, std::optional<int> lit, const CaptionStyle& style, int W, int H,
                                                     std::optional<int> shown) {
    if (words.isEmpty() || W <= 0 || H <= 0) return nullptr;
    // The look, less its place in the frame (placed after drawing).
    CaptionStyle look = style;
    look.y = 0;
    look.x.reset();
    QJsonObject so{{"w", QJsonArray::fromStringList(words)}, {"l", lit ? *lit : -1}, {"n", shown ? *shown : -1}, {"s", codec::encode(look)}};
    const TextKey key{styleKey(so), W, H};
    std::shared_ptr<const Pixmap> drawn;
    {
        QMutexLocker l(&textLock);
        drawn = captionCache.value(key);
    }
    // The drawn text's size within the picture, without its margin.
    double pad = 0;
    if (!drawn) {
        // Sizes are given for a frame 1080 pixels on its shorter side.
        const double k = std::min(W, H) / 1080.0;
        const double pt = style.size * k;
        const bool custom = style.fontName && !style.fontName->isEmpty();
        QFont font(custom ? *style.fontName : systemFamily());
        font.setPointSizeF(pt);
        // A chosen font in its bold face or its regular one; the system font heavy or medium.
        font.setWeight(custom ? (style.isBold() ? QFont::Bold : QFont::Normal) : (style.isBold() ? QFont::ExtraBold : QFont::Medium));
        const double letter = style.tracking ? *style.tracking / 100 * pt : 0;
        if (letter != 0) font.setLetterSpacing(QFont::AbsoluteSpacing, letter);
        QImage probe = pointImage(1, 1);
        const QFontMetricsF fm(font, &probe);
        // A little wider than a plain space: an outline eats into the gap.
        const double gap = pt * 0.06;
        const QString text = words.join(u' ');
        auto lines = layoutWords(text, fm, W * 0.86, gap, letter);
        // Wrapped: as narrow as keeps the same number of lines, so they come out even, not one word left alone below.
        if (lines.size() > 1) {
            const size_t count = lines.size();
            double lo = 0, hi = W * 0.86;
            for (int i = 0; i < 10; ++i) {
                const double mid = (lo + hi) / 2;
                if (layoutWords(text, fm, mid, gap, letter).size() <= count) hi = mid; else lo = mid;
            }
            lines = layoutWords(text, fm, hi, gap, letter);
        }
        const double tw = std::ceil(widest(lines)) + 1;
        const double lh = fm.lineSpacing();
        const double th = std::ceil(lh * lines.size());
        const double reach = style.showsShadow() ? (style.shadow->blur * 1.5 + style.shadow->distance) * k : 0;
        // Room for the outline and the shadow.
        pad = std::ceil(pt * 0.3 + reach);
        const int w = int(tw + pad * 2), h = int(th + pad * 2);
        if (w <= 0 || h <= 0 || w >= 16384 || h >= 16384) return nullptr;
        QImage img = pointImage(w, h);
        {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            QPainterPath all;
            std::vector<std::pair<QPainterPath, bool>> wordPaths;
            int index = 0;
            for (size_t i = 0; i < lines.size(); ++i) {
                const CaptionAlign a = style.alignment();
                const double left = pad + (a == CaptionAlign::left ? 0 : a == CaptionAlign::right ? tw - lines[i].width : (tw - lines[i].width) / 2);
                const double base = pad + lh * i + fm.ascent();
                for (qsizetype n = 0; n < lines[i].words.size(); ++n, ++index) {
                    // Words yet to be said are left clear, so the ones showing never move as the rest arrive.
                    if (shown && index >= *shown) continue;
                    QPainterPath path;
                    path.addText(QPointF(left + lines[i].x[size_t(n)], base), font, lines[i].words[n]);
                    all.addPath(path);
                    wordPaths.emplace_back(path, lit && *lit == index);
                }
            }
            if (style.outline) {
                // AppKit's stroke width 22 is 22% of the point size, centred on the outline.
                p.strokePath(all, QPen(qcolor(style.outlineColor), pt * 0.22, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                p.fillPath(all, qcolor(style.outlineColor));
            }
            for (const auto& [path, isLit] : wordPaths) p.fillPath(path, qcolor(isLit ? style.highlightColor : style.textColor));
        }
        if (style.showsShadow()) img = withShadow(img, *style.shadow, k);
        auto made = toPixmap(img, int(pad), int(pad));
        // The margin rides along in x/y of the cached picture.
        drawn = made;
        QMutexLocker l(&textLock);
        if (!captionCache.contains(key)) {
            captionCache.insert(key, drawn);
            captionOrder.push_back(key);
            captionBytes += size_t(w) * h * 4;
            while (captionBytes > captionLimit && captionOrder.size() > 1) {
                if (auto old = captionCache.take(captionOrder.front())) captionBytes -= size_t(old->image.width) * old->image.height * 4;
                captionOrder.pop_front();
            }
        }
    }
    pad = drawn->x;
    // The text itself (not its margin) with its left, middle or right at the style's place, kept inside the frame.
    const double tw = drawn->image.width - pad * 2, th = drawn->image.height - pad * 2;
    const double ax = style.across() * W;
    double x = ax - tw / 2;
    if (style.alignment() == CaptionAlign::left) x = ax;
    else if (style.alignment() == CaptionAlign::right) x = ax - tw;
    x = std::max(0.0, std::min(x, W - tw));
    const double cyUp = (1 - style.y) * H;
    const double yUp = std::max(0.0, std::min(cyUp - th / 2, H - th));
    auto placed = std::make_shared<Pixmap>(*drawn);
    placed->x = int(std::round(x - pad));
    // Core Image's y runs up: the picture's bottom edge is at yUp − pad.
    placed->y = H - (int(std::round(yUp - pad)) + drawn->image.height);
    return placed;
}

} // namespace er
