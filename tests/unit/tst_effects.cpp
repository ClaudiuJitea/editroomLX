// The model checks the Mac added in 1.1.3–1.3.7 (SelfTest.swift): AUDIO CROSSFADE (model part), LOCK DESELECTS,
// LEVELS MIDTONES, CUBE FILES, TRACKS (names), SPEED MANY STICKY, SPEED MIXED, TRANSITIONS MANY, TRANSITION ROOM,
// LOG LOOK (model part), plus the new model types (effects, equalizer, X/Y moves) through the .room codec. Same inputs,
// same expected outputs.
#include "editor/EditorModel.h"
#include "model/Codec.h"
#include "model/Effects.h"
#include "model/Project.h"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QTest>
#include <cmath>

using namespace er;

class TestEffects : public QObject {
    Q_OBJECT

    static MediaAsset file(double duration) {
        MediaAsset a;
        a.path = QStringLiteral("/tmp/Room.mov"); a.name = QStringLiteral("Room.mov"); a.kind = MediaKind::video;
        a.duration = duration; a.width = 1920; a.height = 1080; a.fps = 30; a.hasAudio = true;
        return a;
    }

private slots:
    // AUDIO CROSSFADE: a dissolve crossfades the sound attached to its clips at equal power; a dip fades down and up;
    // unlinked sound is left alone.
    void audioCrossfade() {
        Project p;
        const MediaAsset video = file(10);
        p.assets = {video};
        p.fps = 30;
        const Uuid v = p.videoTracks[0].id, au = p.audioTracks[0].id;
        const Uuid la = newUuid(), lb = newUuid();
        Clip va(v, ClipKind::video, 0, 2); va.assetID = video.id; va.linkID = la;
        Clip aa(au, ClipKind::audio, 0, 2); aa.assetID = video.id; aa.linkID = la;
        Clip vb(v, ClipKind::video, 2, 2, 3); vb.assetID = video.id; vb.linkID = lb;
        Clip ab(au, ClipKind::audio, 2, 2, 3); ab.assetID = video.id; ab.linkID = lb;
        Transition t; t.duration = 1;
        vb.transitionIn = t;
        p.clips = {va, aa, vb, ab};
        const auto xa = p.audioCrossfade(p.clips[1]), xb = p.audioCrossfade(p.clips[3]);
        QVERIFY(std::abs(xb.leadIn - 1) < 1e-6 && xa.tailOut == 0);
        QVERIFY(xb.fadeIn && std::abs(xb.fadeIn->start - 1) < 1e-6 && std::abs(xb.fadeIn->end - 2) < 1e-6);
        QVERIFY(xa.fadeOut && std::abs(xa.fadeOut->start - 1) < 1e-6 && std::abs(xa.fadeOut->end - 2) < 1e-6);
        QVERIFY(std::abs(xa.gain(1.5) - 0.7071) < 0.01 && std::abs(xb.gain(1.5) - 0.7071) < 0.01 && xb.gain(2.5) == 1);
        Project dip = p;
        dip.clips[2].transitionIn->kind = TransitionKind::dipToBlack;
        const auto da = dip.audioCrossfade(dip.clips[1]), db = dip.audioCrossfade(dip.clips[3]);
        QVERIFY(da.tailOut == 0 && db.leadIn == 0);
        QVERIFY(da.fadeOut && std::abs(da.fadeOut->start - 1.5) < 1e-6 && da.fadeOut->end == 2 && !da.fadeOut->power);
        QVERIFY(db.fadeIn && db.fadeIn->start == 2 && std::abs(db.fadeIn->end - 2.5) < 1e-6);
        Project loose = p;
        loose.clips[3].linkID.reset();
        QVERIFY(loose.audioCrossfade(loose.clips[3]).isNone() && loose.audioCrossfade(loose.clips[1]).isNone());
    }

    // LOCK DESELECTS: locking lets go of its picked clips; a linked clip on another track stays picked; unlocking
    // (undo) doesn't pick anything again.
    void lockDeselects() {
        Project p;
        const Uuid v1 = p.videoTracks[0].id, a1 = p.audioTracks[0].id, link = newUuid(), asset = newUuid();
        Clip v(v1, ClipKind::video, 0, 2); v.assetID = asset; v.linkID = link;
        Clip a(a1, ClipKind::audio, 0, 2); a.assetID = asset; a.linkID = link;
        p.clips = {v, a};
        EditorModel m;
        m.load(p);
        m.setSelection({v.id, a.id});
        m.mutate([&](Project& q) { q.updateTrack(v1, [](Track& t) { t.locked = true; }); });
        QCOMPARE(m.selection(), IdSet({a.id}));
        m.undo();
        QCOMPARE(m.selection(), IdSet({a.id}));
    }

    // LEVELS MIDTONES: Photoshop's middle value.
    void levelsMidtones() {
        LevelsAdjust lv;
        lv.midtones = 2;
        const int n = ClipEffectsMath::adjustDimension;
        const auto table = ClipEffectsMath::adjustTable(std::nullopt, lv);
        auto at = [&](int i) { return table.empty() ? -1.0 : double(table[((size_t(i) * n + i) * n + i) * 4]); };
        const double x = double(n / 2) / double(n - 1);
        QVERIFY(std::abs(at(n / 2) - std::pow(x, 0.5)) < 0.002 && at(0) < 0.001 && at(n - 1) > 0.999);
        LevelsAdjust narrowed; narrowed.black = 20; narrowed.white = 220; narrowed.midtones = 0.6;
        QVERIFY(std::abs(narrowed.midtonesAt(narrowed.midPoint()).value_or(1) - 0.6) < 0.001);
        const auto old = codec::decodeDocument(R"({"version":1,"project":{"clips":[{"id":"6F1D8C64-1B2E-4C38-9A6E-0B9C1F6A1B2C","trackID":"6F1D8C64-1B2E-4C38-9A6E-0B9C1F6A1B2D","kind":"image","levels":{"on":true,"black":10,"white":240}}]}})");
        QVERIFY(old.document && old.document->project.clips[0].levels && old.document->project.clips[0].levels->gamma() == 1);
        QVERIFY(LevelsAdjust().isNeutral() && !lv.isNeutral());
        LevelsAdjust shown;
        QVERIFY(std::abs(shown.midPoint() - 127.5) < 0.01 && !shown.midtonesAt(128));
        shown.midtones = shown.midtonesAt(64);
        QVERIFY(std::abs(shown.gamma() - 1.994) < 0.01 && std::abs(shown.midPoint() - 64) < 0.01);
        LevelsAdjust wide; wide.black = 30; wide.white = 200;
        wide.midtones = wide.midtonesAt(0);
        QVERIFY(std::abs(wide.midPoint() - 32) < 0.01);
        wide.midtones = wide.midtonesAt(255);
        QVERIFY(std::abs(wide.midPoint() - 198) < 0.01);
    }

    // CUBE FILES (issue #23).
    void cubeFiles() {
        QString rows;
        for (int b = 0; b < 2; ++b) for (int g = 0; g < 2; ++g) for (int r = 0; r < 2; ++r)
            rows += QStringLiteral("%1.0 %2.0 %3.0\n").arg(r).arg(g).arg(b);
        const QString dji = QStringLiteral("# Created by DJI\n# D-Log M to Rec.709\n\nLUT_3D_SIZE\t2\n") + rows;
        QString tabRows = rows;
        tabRows.replace(u' ', u'\t').replace(QStringLiteral("\n"), QStringLiteral(" # row\r\n"));
        const QString tabs = QStringLiteral("TITLE \"Tabs\"\nDOMAIN_MIN 0 0 0\nLUT_3D_SIZE 2\n") + tabRows;
        QTemporaryDir dir;
        const QString latin = dir.filePath(QStringLiteral("latin.cube"));
        QFile f(latin);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write((QStringLiteral("# © 2019\nLUT_3D_SIZE 2\n") + rows).toLatin1());
        f.close();
        QVERIFY(CubeLUT::parse(dji) && CubeLUT::parse(dji)->size() == 2);
        QVERIFY(CubeLUT::parse(tabs) && CubeLUT::parse(tabs)->size() == 2);
        QVERIFY(CubeLUT::load(latin) && CubeLUT::load(latin)->size() == 2);
        QVERIFY(!CubeLUT::parse(QStringLiteral("LUT_3D_SIZE 2\n0 0 0\n")));
        const RGB o = CubeLUT::parse(dji)->sample({0.25, 0.5, 0.75});
        QVERIFY(std::abs(o.r - 0.25) + std::abs(o.g - 0.5) + std::abs(o.b - 0.75) < 1e-6);
    }

    // TRACKS (names): spaces trimmed, kept by saving, a blank one unnames; old tracks have none.
    void trackNames() {
        Track music(TrackKind::audio);
        music.rename(QStringLiteral(" Music "));
        Track blank = music;
        blank.rename(QStringLiteral("  "));
        QCOMPARE(music.name.value_or(QString()), QStringLiteral("Music"));
        QVERIFY(!blank.name);
        Project p;
        p.audioTracks[0] = music;
        const auto back = codec::decodeDocument(codec::saveBytes(SavedDocument{1, p, {}}));
        QVERIFY(back.document);
        QCOMPARE(back.document->project.audioTracks[0].name.value_or(QString()), QStringLiteral("Music"));
        QVERIFY(!back.document->project.audioTracks[1].name);
    }

    // SPEED MANY STICKY and SPEED MIXED.
    void speedMany() {
        Project p;
        const Uuid v = p.videoTracks[0].id;
        std::vector<Clip> clips;
        IdSet ids;
        double t = 0;
        for (int i = 0; i < 4; ++i) {
            Clip c(v, ClipKind::video, t, 1); c.assetID = newUuid(); c.speed = 4;
            clips.push_back(c); ids.insert(c.id);
            t += 1;
        }
        p.clips = clips;
        Project q = p;
        q.retime(ids, true, [](Clip& c) { c.speed = 1; });
        std::vector<Clip> track;
        for (const auto& c : q.clips) if (c.trackID == v) track.push_back(c);
        std::sort(track.begin(), track.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        for (size_t i = 0; i + 1 < track.size(); ++i) QVERIFY(track[i].end() <= track[i + 1].start + 1e-6);
        for (const auto& c : track) QVERIFY(std::abs(c.duration - 4) < 0.01);

        QStringList bad;
        for (bool sticky : {true, false}) {
            for (const std::vector<int>& picks : std::vector<std::vector<int>>{{2, 3}, {1, 3}, {0, 1, 2, 3, 4, 5}, {3, 4, 5}, {2}}) {
                Project r;
                const Uuid rv = r.videoTracks[0].id, ra = r.audioTracks[0].id;
                std::vector<Clip> all, videos;
                double at = 0;
                const double speeds[] = {1, 6, 4, 2, 6, 1.5}, lengths[] = {0.8, 0.8, 1.2, 2.5, 0.9, 3};
                for (int k = 0; k < 6; ++k) {
                    const Uuid link = newUuid(), asset = newUuid();
                    Clip cv(rv, ClipKind::video, at, lengths[k]); cv.assetID = asset; cv.linkID = link; cv.speed = speeds[k];
                    Clip ca(ra, ClipKind::audio, at, lengths[k]); ca.assetID = asset; ca.linkID = link; ca.speed = speeds[k];
                    all.push_back(cv); all.push_back(ca); videos.push_back(cv);
                    at += lengths[k];
                }
                r.clips = all;
                IdSet chosen;
                for (int i : picks) chosen.insert(videos[size_t(i)].id);
                r.retime(r.linked(chosen), sticky, [](Clip& c) { c.speed = 1; c.ramp.reset(); });
                for (const Uuid& tr : {rv, ra}) {
                    std::vector<Clip> lane;
                    for (const auto& c : r.clips) if (c.trackID == tr) lane.push_back(c);
                    std::sort(lane.begin(), lane.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
                    for (size_t i = 0; i + 1 < lane.size(); ++i)
                        if (!(lane[i].end() <= lane[i + 1].start + 1e-6)) bad << QStringLiteral("sticky=%1 picks=%2").arg(sticky).arg(picks.size());
                }
            }
        }
        QVERIFY2(bad.isEmpty(), qPrintable(bad.join(QStringLiteral(" | "))));
    }

    // TRANSITIONS MANY: a dissolve into each of two picked clips, one undo step.
    void transitionsMany() {
        Project p;
        const Uuid v = p.videoTracks[0].id;
        Clip a(v, ClipKind::solid, 0, 2), b(v, ClipKind::solid, 2, 2), c(v, ClipKind::solid, 4, 2);
        p.clips = {a, b, c};
        EditorModel m;
        m.load(p);
        m.setTransitions({b.id, c.id}, [](std::optional<Transition>& t) { t = Transition(); });
        QVERIFY(m.project().clip(b.id)->transitionIn && m.project().clip(c.id)->transitionIn && !m.project().clip(a.id)->transitionIn);
        m.undo();
        QVERIFY(!m.project().clip(b.id)->transitionIn && !m.project().clip(c.id)->transitionIn);
    }

    // TRANSITION ROOM: a dissolve between clips with no spare footage trims the start of the one coming in (and its
    // sound) and closes the gap after it; a speed change never takes a clip past the end of its file.
    void transitionRoom() {
        Project p;
        const Uuid v = p.videoTracks[0].id, au = p.audioTracks[0].id;
        const MediaAsset f = file(4);
        p.assets = {f};
        std::vector<Clip> all;
        for (int k = 0; k < 3; ++k) {
            const Uuid link = newUuid();
            Clip cv(v, ClipKind::video, k * 4.0, 4); cv.assetID = f.id; cv.linkID = link;
            Clip ca(au, ClipKind::audio, k * 4.0, 4); ca.assetID = f.id; ca.linkID = link;
            all.push_back(cv); all.push_back(ca);
        }
        p.clips = all;
        EditorModel m;
        m.load(p);
        const Clip b = all[2], c = all[4];
        m.setTransitions({b.id, c.id}, [](std::optional<Transition>& t) { t = Transition(); });
        const double want = Transition().duration;
        const Project q = m.project();
        const Clip bv = *q.clip(b.id), bs = *q.clip(all[3].id), cv = *q.clip(c.id);
        QVERIFY(std::abs(bv.sourceStart - want) < 0.02 && std::abs(bs.sourceStart - want) < 0.02 && std::abs(bv.duration - (4 - want)) < 0.02);
        QVERIFY(std::abs(bv.start - 4) < 1e-6 && std::abs(cv.start - bv.end()) < 0.02 && std::abs(q.clip(all[5].id)->start - cv.start) < 1e-6);
        for (const Clip& id : {b, c}) {
            const Clip& into = *q.clip(id.id);
            auto span = q.transitionSpan(*q.previousTouching(into), into);
            QVERIFY(span && span->end - span->start >= want - 0.02);
        }
        m.undo();
        QVERIFY(m.project().clips == all);
        Project r = p;
        for (auto& x : r.clips) if (x.linkID == all[0].linkID) x.sourceStart = 1;
        r.retime({all[0].id, all[1].id}, false, [](Clip& x) { x.speed = 1; });
        for (const auto& x : r.clips)
            if (x.linkID == all[0].linkID) QVERIFY(x.sourceStart + x.sourceLength() <= 4 + 1e-3 && std::abs(x.duration - 3) < 0.02);
        Project s2 = p;
        for (auto& x : s2.clips) if (x.linkID == all[0].linkID) x.speed = 1;
        s2.retime({all[0].id, all[1].id}, true, [](Clip& x) { x.speed = 0.5; });
        QVERIFY(std::abs(s2.clip(all[0].id)->duration - 8) < 0.02);
    }

    // LOG LOOK (model part): only a .cube look marked for Log keeps the Log image; old projects, grades switched off
    // and built-in looks don't; the grade's cube for a Log clip leaves out Exposure and Temperature.
    void logLook() {
        ColorGrade g;
        g.look = QStringLiteral("/luts/slog.cube");
        QVERIFY(!g.keepsLog());
        g.lookIsLog = true;
        QVERIFY(g.keepsLog());
        ColorGrade off = g; off.off = true;
        QVERIFY(!off.keepsLog());
        ColorGrade builtIn; builtIn.look = QStringLiteral("Warm film"); builtIn.lookIsLog = true;
        QVERIFY(!builtIn.keepsLog());
        ColorGrade exp; exp.exposure = 1; exp.temperature = 20;
        QVERIFY(GradeBaker::cube(exp));
        QVERIFY(!GradeBaker::cube(exp, true));   // both moved to the camera conversion: nothing left for the cube
        ColorGrade marked; marked.lookIsLog = true;
        QVERIFY(marked.isNeutral());
    }

    // Hue/Saturation: Master moves every colour; a range only colours near it, fading by 45°; neighbouring ranges'
    // shares add to the whole.
    void hueSaturation() {
        HueSaturation hs;
        hs.shifts[HueSaturation::Range::reds].saturation = -100;
        double r = 1, g = 0, b = 0;
        ClipEffectsMath::adjust(r, g, b, hs);
        QVERIFY(std::abs(r - g) < 1e-9 && std::abs(g - b) < 1e-9);   // red made grey
        double r2 = 0, g2 = 0, b2 = 1;
        ClipEffectsMath::adjust(r2, g2, b2, hs);
        QVERIFY(b2 > 0.999 && r2 < 1e-9);                             // blue untouched
        HueSaturation both;
        both.shifts[HueSaturation::Range::yellows].saturation = -100;
        both.shifts[HueSaturation::Range::greens].saturation = -100;
        double r3 = 0.5, g3 = 1, b3 = 0;                              // 90°, between yellows and greens
        ClipEffectsMath::adjust(r3, g3, b3, both);
        QVERIFY(std::abs(r3 - g3) < 1e-9 && std::abs(g3 - b3) < 1e-9);
        QVERIFY(HueSaturation().isNeutral() && !hs.isNeutral());
        QVERIFY(ClipEffectsMath::adjustTable(HueSaturation(), LevelsAdjust()).empty());
    }

    // Green screen: pure green goes, skin stays; the table is premultiplied.
    void greenScreen() {
        const auto t = ClipEffectsMath::keyTable(ChromaKey());
        const int n = ClipEffectsMath::keyDimension;
        auto at = [&](int r, int g, int b) { return &t[((size_t(b) * n + g) * n + r) * 4]; };
        QVERIFY(at(0, n - 1, 0)[3] < 0.001);
        const float* skin = at(int(0.9 * (n - 1)), int(0.7 * (n - 1)), int(0.6 * (n - 1)));
        QVERIFY(skin[3] > 0.999);
        ChromaKey blue; blue.blue = true;
        QVERIFY(ClipEffectsMath::keyTable(blue)[((size_t(n - 1) * n + 0) * n + 0) * 4 + 3] < 0.001);
    }

    // The equalizer's presets, keys and limits.
    void equalizer() {
        QCOMPARE(Equalizer::key(Equalizer::Preset::clearerVoice), QStringLiteral("clearer_voice"));
        QCOMPARE(Equalizer::title(Equalizer::Preset::backgroundMusic), QStringLiteral("Background Music"));
        Equalizer e = Equalizer::equalizer(Equalizer::Preset::phoneCall);
        e.on = false;
        QVERIFY(e.preset() == Equalizer::Preset::phoneCall && !e.active());
        QVERIFY(!Equalizer().active() && !Equalizer().preset());
        Equalizer rumble; rumble.cutRumble = true;
        QVERIFY(rumble.active());
        // Read clamped to ±12 dB, as the Mac's decoder does.
        const auto d = codec::decodeDocument(R"({"version":1,"project":{"clips":[{"id":"6F1D8C64-1B2E-4C38-9A6E-0B9C1F6A1B2C","trackID":"6F1D8C64-1B2E-4C38-9A6E-0B9C1F6A1B2D","kind":"audio","eq":{"bass":30,"mid":-40}}]}})");
        QVERIFY(d.document);
        QCOMPARE(d.document->project.clips[0].eq->bass, 12.0);
        QCOMPARE(d.document->project.clips[0].eq->mid, -12.0);
        QVERIFY(d.document->project.clips[0].eq->on);
        Project p;
        Clip a(p.audioTracks[0].id, ClipKind::audio, 4, 2); a.eq = Equalizer::equalizer(Equalizer::Preset::fuller);
        Clip b(p.audioTracks[0].id, ClipKind::audio, 0, 2); b.eq = Equalizer();
        p.clips = {a, b};
        QVERIFY(p.usesEqualizer());
        QCOMPARE(p.equalizerSpans()[p.audioTracks[0].id].size(), size_t(1));
    }

    // Blend modes' names and agents' keys.
    void blendModes() {
        QCOMPARE(Blend::key(BlendMode::colorBurn), QStringLiteral("color_burn"));
        QVERIFY(Blend::fromKey(QStringLiteral("Soft Light")) == BlendMode::softLight);
        QCOMPARE(Blend::label(BlendMode::linearBurn), QStringLiteral("Linear Burn"));
        size_t n = 0;
        for (const auto& g : Blend::groups()) n += g.size();
        QCOMPARE(n, size_t(18));
        QVERIFY(ClipBlend().mode == BlendMode::screen && !ClipBlend().isNeutral());
    }

    // X/Y moves and zooms from a scale: the framing in between, and a head trim keeps them on their picture.
    void axisMoves() {
        ClipTransform t;
        t.x = 0.3;
        t.xMove = AxisMove::starter(ZoomMove::Mode::zoomIn, -0.2, 4);
        QVERIFY(std::abs(t.at(0)->x + 0.2) < 1e-9);
        QVERIFY(std::abs(t.at(4)->x - 0.3) < 1e-9);
        ClipTransform z;
        z.scale = 3;
        z.zoom = ZoomMove::starter(ZoomMove::Mode::zoomIn, 4);
        z.zoom->from = 2;
        QVERIFY(std::abs(z.at(0)->scale - 2) < 1e-9 && std::abs(z.at(4)->scale - 3) < 1e-9);
        ClipTransform plainZoom;   // from 100%: the old maths exactly
        plainZoom.scale = 2; plainZoom.x = 0.4;
        plainZoom.zoom = ZoomMove::starter(ZoomMove::Mode::zoomIn, 4);
        const auto mid = plainZoom.at(plainZoom.zoom->p2 / 2);
        const double k = plainZoom.zoom->amount(plainZoom.zoom->p2 / 2);
        QVERIFY(std::abs(mid->scale - (1 + k)) < 1e-9 && std::abs(mid->x - 0.4 * k) < 1e-9);
        Clip c(newUuid(), ClipKind::video, 0, 4);
        c.transform = t;
        c.trimHead(1);
        QVERIFY(std::abs(c.transform->xMove->p2 - std::max(0.0, t.xMove->p2 - 1)) < 1e-9);
        // Kept inside the picture when zoomed in.
        ClipTransform big; big.scale = 1.5; big.x = 0.9; big.xMove = AxisMove::starter(ZoomMove::Mode::zoomIn, -0.9, 4);
        big.clampOffsets();
        QVERIFY(std::abs(big.x - 0.25) < 1e-9 && std::abs(big.xMove->from + 0.25) < 1e-9);
    }

    // Every new field through the .room codec and back, as the Mac writes them.
    void codecRoundTrip() {
        Project p;
        Clip v(p.videoTracks[0].id, ClipKind::video, 0, 3);
        ClipMask mask; mask.corners = 40; mask.shadow = 30; v.mask = mask;
        v.greenScreen = ChromaKey();
        TextShadow sh; sh.angle = 135; v.dropShadow = sh;
        HueSaturation hs; hs.shifts[HueSaturation::Range::blues].hue = 20; v.hueSaturation = hs;
        LevelsAdjust lv; lv.midtones = 1.4; v.levels = lv;
        FilmGrain grain; grain.chroma = 0; v.grain = grain;
        ClipBlend blend; blend.mode = BlendMode::softLight; blend.opacity = 70; v.blend = blend;
        ClipTransform tf; tf.scale = 1.4; tf.zoom = ZoomMove::starter(ZoomMove::Mode::inOut, 3); tf.zoom->from = 1.2;
        tf.yMove = AxisMove::starter(ZoomMove::Mode::zoomOut, 0.1, 3); v.transform = tf;
        ColorGrade g; g.look = QStringLiteral("/x.cube"); g.lookIsLog = true; v.grade = g;
        Clip a(p.audioTracks[0].id, ClipKind::audio, 0, 3);
        VoiceIsolation vi; vi.amount = 60; a.voiceIsolation = vi;
        a.eq = Equalizer::equalizer(Equalizer::Preset::crisper);
        Clip t(p.videoTracks[1].id, ClipKind::text, 0, 3);
        t.text.outline = TextOutline(); t.text.shadow = TextShadow(); t.text.tracking = 12;
        p.clips = {v, a, t};
        p.videoTracks[0].name = QStringLiteral("B-roll");
        CaptionTrack cap; cap.style.fontName = QStringLiteral("Inter"); cap.style.align = CaptionAlign::left; cap.style.reveal = true;
        cap.style.shadow = TextShadow(); cap.style.tracking = -5; cap.style.x = 0.2; cap.style.bold = false;
        p.captions = cap;
        const QByteArray bytes = codec::saveBytes(SavedDocument{1, p, {}});
        const auto back = codec::decodeDocument(bytes);
        QVERIFY2(back.document, qPrintable(back.error));
        QVERIFY(back.document->project == p);
        QCOMPARE(codec::saveBytes(*back.document), bytes);
        // Shapes as Swift writes them: the Hue/Saturation ranges as a keyed object, blend modes by raw value.
        const QJsonObject clip = QJsonDocument::fromJson(bytes).object()[QStringLiteral("project")].toObject()[QStringLiteral("clips")].toArray()[0].toObject();
        QVERIFY(clip[QStringLiteral("hueSaturation")].toObject()[QStringLiteral("shifts")].toObject().contains(QStringLiteral("blues")));
        QCOMPARE(clip[QStringLiteral("blend")].toObject()[QStringLiteral("mode")].toString(), QStringLiteral("softLight"));
        // Nil stays out: a plain clip writes none of the new keys.
        Project plain;
        plain.clips = {Clip(plain.videoTracks[0].id, ClipKind::solid, 0, 1)};
        const QJsonObject solid = QJsonDocument::fromJson(codec::saveBytes(SavedDocument{1, plain, {}})).object()[QStringLiteral("project")]
                                      .toObject()[QStringLiteral("clips")].toArray()[0].toObject();
        for (const char* k : {"mask", "greenScreen", "dropShadow", "hueSaturation", "levels", "grain", "blend", "voiceIsolation", "eq"})
            QVERIFY2(!solid.contains(QLatin1String(k)), k);
    }

    // Trim blockers: what stops a sticky trim, by side.
    void trimBlockers() {
        Project p;
        const Uuid a1 = p.audioTracks[0].id;
        Clip tail(a1, ClipKind::audio, 3, 2);
        Clip moving(a1, ClipKind::audio, 0, 2);
        p.clips = {moving, tail};
        Clip longer = moving; longer.duration = 4;
        const auto b = p.trimBlockers({{moving.id, longer}});
        QCOMPARE(b.size(), size_t(1));
        QVERIFY(b[0].clipID == tail.id && !b[0].isRightEdge);
    }
};

QTEST_MAIN(TestEffects)
#include "tst_effects.moc"
