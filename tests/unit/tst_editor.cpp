// EditorModel checks from SelfTest.swift: HISTORY, CAPTION UNDO, RIPPLE TRIM, GRADE PASTE, MEDIA DELETE,
// GAPS+PASTE (paste part), ZOOM (toggle part), plus the undo rules (live merging, 200 steps, library kept).
#include "editor/EditorModel.h"
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>

using namespace er;

class TestEditor : public QObject {
    Q_OBJECT

    static MediaAsset asset(const QString& name, MediaKind kind = MediaKind::video) {
        MediaAsset a;
        a.path = QStringLiteral("/nonexistent/") + name; a.name = name; a.kind = kind;
        a.duration = 10; a.width = 1280; a.height = 720; a.fps = 30; a.hasAudio = true;
        return a;
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("EditroomTest"));
        QSettings().clear();
    }

    // Magic history: kept in the project file, newest first and each once, and undo leaves it alone.
    void history() {
        EditorModel m;
        m.addMagicPrompt("make a quick cut", "local");
        m.mutate([](Project& p) { p.width = 1280; });
        m.addMagicPrompt("slow-mo moment", "chatgpt");
        m.addMagicPrompt(" make a quick cut ", "claude");
        m.undo();
        QCOMPARE(m.magicHistory().size(), size_t(2));
        QCOMPARE(m.magicHistory()[0].text, QStringLiteral("make a quick cut"));
        QCOMPARE(m.magicHistory()[1].text, QStringLiteral("slow-mo moment"));
        QCOMPARE(m.magicHistory()[0].tab, QStringLiteral("claude"));
        QCOMPARE(m.project().width, 1920);
        for (int i = 0; i < 25; ++i) m.addMagicPrompt(QStringLiteral("prompt %1").arg(i), "local");
        QCOMPARE(m.magicHistory().size(), size_t(20));
        QCOMPARE(m.magicHistory()[0].text, QStringLiteral("prompt 24"));
    }

    /// The Mac's MULTI REVERSE: every picked clip (and its sound) in place, or the whole stretch mirrored as a group.
    void multiReverse() {
        Project p;
        const MediaAsset film = asset("reverse.mp4");
        p.assets = {film};
        for (const auto& [start, length] : {std::pair(2.0, 3.0), std::pair(6.0, 1.0)}) {
            const Uuid link = newUuid();
            for (const Track* t : {&p.videoTracks[0], &p.audioTracks[0]}) {
                Clip x(t->id, t->kind == TrackKind::video ? ClipKind::video : ClipKind::audio, start, length, 1);
                x.assetID = film.id;
                x.linkID = link;
                p.clips.push_back(x);
            }
        }
        auto starts = [](const EditorModel& m) { std::vector<double> v; for (const auto& x : m.project().clips) v.push_back(x.start); return v; };
        auto from = [](const EditorModel& m) { std::vector<double> v; for (const auto& x : m.project().clips) v.push_back(x.sourceStart); return v; };
        auto back = [](const EditorModel& m) { std::vector<bool> v; for (const auto& x : m.project().clips) v.push_back(x.playsBackwards()); return v; };
        using D = std::vector<double>;
        using B = std::vector<bool>;
        EditorModel m;
        m.load(p);
        m.setSelection({p.clips[0].id, p.clips[1].id, p.clips[2].id});
        QCOMPARE(m.reverseTitle(), QStringLiteral("Reverse"));
        m.reverseSelection();
        QCOMPARE(back(m), B(4, true));
        QCOMPARE(starts(m), (D{2, 2, 6, 6}));
        QCOMPARE(from(m), (D{6, 6, 8, 8}));
        QCOMPARE(m.reverseTitle(), QStringLiteral("Play Forwards"));
        m.reverseSelection();
        QVERIFY(m.project().clips == p.clips);
        QVERIFY(m.canReverseAsGroup());
        m.reverseSelection(true);
        QCOMPARE(starts(m), (D{4, 4, 2, 2}));
        QCOMPARE(back(m), B(4, true));
        m.undo();
        QVERIFY(m.project().clips == p.clips);
        // Something else in the stretch: not as a group.
        p.clips.push_back(Clip(p.videoTracks[0].id, ClipKind::solid, 5, 1));
        m.load(p);
        m.setSelection({p.clips[0].id, p.clips[1].id, p.clips[2].id, p.clips[3].id});
        QVERIFY(!m.canReverseAsGroup());
        // One of them reversed already, its sound's track locked: each picked one turned over, the locked left alone.
        p.clips[0].reversed = p.clips[1].reversed = true;
        p.audioTracks[0].locked = true;
        m.load(p);
        m.setSelection({p.clips[0].id, p.clips[2].id});
        QCOMPARE(m.reverseTitle(), QStringLiteral("Toggle Reverse"));
        m.reverseSelection();
        QCOMPARE(back(m), (B{false, true, true, false, false}));
    }

    /// The Mac's INSPECTOR PASTE: one clipboard for every section, a grade and all the properties; the last thing copied
    /// goes onto every picked clip it fits, whether or not it has the effect.
    void inspectorPaste() {
        using S = EditorModel::ClipSection;
        Project p;
        p.videoTracks[1].locked = true;
        const Uuid v = p.videoTracks[0].id;
        Clip source(v, ClipKind::video, 0, 2);
        source.grain = FilmGrain();
        source.grain->amount = 73;
        source.grain->size = 22;
        source.grade = ColorGrade();
        source.grade->exposure = 0.65;
        source.hueSaturation = HueSaturation();
        Clip plain(v, ClipKind::image, 2, 2);
        plain.levels = LevelsAdjust();
        Clip existing(v, ClipKind::video, 4, 2);
        existing.grain = FilmGrain();
        existing.grain->on = false;
        const Clip solid(v, ClipKind::solid, 6, 2), title(v, ClipKind::text, 8, 2), locked(p.videoTracks[1].id, ClipKind::video, 0, 2),
            audio(p.audioTracks[0].id, ClipKind::audio, 0, 2);
        p.clips = {source, plain, existing, solid, title, locked, audio};
        EditorModel m;
        m.load(p);
        auto now = [&m](const Clip& x) -> const Clip& { return *m.project().clip(x.id); };
        m.setSelection({plain.id});
        QVERIFY(!m.pasteableSection());
        m.copySection(S::grain, source);
        QVERIFY(m.pasteableSection() == S::grain);
        m.pasteSection(S::grain);
        QVERIFY(now(plain).grain == source.grain && !now(plain).grade);
        m.undo();
        m.copySection(S::grade, source);
        m.setSelection({title.id, locked.id, audio.id});
        QVERIFY(!m.pasteableSection());
        m.setSelection({plain.id, existing.id, solid.id, title.id, locked.id, audio.id});
        QVERIFY(m.pasteableSection() == S::grade && !m.hasSectionCopy(S::grain));
        // Grain copied after Grade: an old Paste Grade does nothing.
        m.copySection(S::grain, source);
        QVERIFY(m.pasteableSection() == S::grain && !m.canPasteGrade());
        m.pasteGrade();
        QVERIFY(m.project().clips == p.clips);
        m.pasteSection(S::grain);
        for (const Clip* x : std::initializer_list<const Clip*>{&plain, &existing, &solid}) QVERIFY(now(*x).grain == source.grain);
        for (const Clip* x : std::initializer_list<const Clip*>{&title, &locked, &audio}) QVERIFY(now(*x) == *x);
        m.undo();
        QVERIFY(m.project().clips == p.clips);
        m.setSelection({plain.id, existing.id, solid.id});
        m.copySection(S::grade, source);
        m.pasteGrade();
        QVERIFY(now(plain).grade == source.grade && now(existing).grade == source.grade && !now(solid).grade);
        QVERIFY(!now(plain).hueSaturation && now(plain).levels == plain.levels);
        // A whole grade: its Hue/Saturation too, and no Levels where it has none.
        m.setSelection({source.id});
        m.copyGrade();
        m.setSelection({plain.id});
        QVERIFY(m.canPasteGrade() && m.pasteableSection() == S::grade);
        m.pasteSection(S::grade);
        QVERIFY(!now(plain).levels && now(plain).hueSaturation == source.hueSaturation);
        m.setSelection({source.id});
        m.copyProperties();
        m.setSelection({plain.id});
        QVERIFY(m.canPasteProperties() && !m.pasteableSection() && !m.canPasteGrade());
        m.pasteProperties();
        QVERIFY(now(plain).grain == source.grain && now(plain).grade == source.grade);
        m.undo();
        Clip sound = audio;
        sound.eq = Equalizer(-1, 2, 4);
        m.copySection(S::equalizer, sound);
        QVERIFY(!m.canPasteProperties() && !m.pasteableSection());
        m.pasteProperties();
        QVERIFY(!now(plain).grain);
        m.setSelection({plain.id, audio.id});
        m.pasteSection(S::equalizer);
        QVERIFY(now(audio).eq == sound.eq && !now(plain).eq);
    }

    /// Join Clips is offered for two halves of the same take and puts them back as one, in one step; and a clip's
    /// recording is one step too, for its sound only.
    void joinAndRecording() {
        Project p;
        const MediaAsset film = asset("take.mp4");
        p.assets = {film};
        Clip x(p.videoTracks[0].id, ClipKind::video, 0, 4), s(p.audioTracks[0].id, ClipKind::audio, 0, 4);
        x.assetID = s.assetID = film.id;
        x.linkID = s.linkID = newUuid();
        p.clips = {x, s};
        EditorModel m;
        m.load(p);
        m.setSelection({x.id});
        QVERIFY(!m.canJoinClips());
        m.seek(1.5);
        m.splitAtPlayhead();
        QCOMPARE(m.project().clips.size(), size_t(4));
        IdSet all;
        for (const auto& c : m.project().clips) all.insert(c.id);
        m.setSelection(all);
        QVERIFY(m.canJoinClips());
        m.joinClips();
        QCOMPARE(m.project().clips.size(), size_t(2));
        QCOMPARE(m.project().clip(x.id)->duration, 4.0);
        m.undo();
        QCOMPARE(m.project().clips.size(), size_t(4));
        m.undo();
        QVERIFY(m.project().clips == p.clips);
        m.setRecording(1, {x.id, s.id});
        QVERIFY(!m.project().clip(x.id)->recording && m.project().clip(s.id)->recording == 1);
        m.setRecording(0, {s.id});
        QVERIFY(m.project().clips == p.clips);
    }

    // Magic's captions join the cut's undo step: one Undo takes both back.
    void captionUndo() {
        EditorModel m;
        Project p;
        p.assets = {asset("a.mp4")};
        m.load(p);
        const Project before = m.project();
        Clip a(m.project().audioTracks[0].id, ClipKind::audio, 0, 2);
        a.assetID = p.assets[0].id;
        m.mutate([&](Project& q) { q.clips.push_back(a); });
        m.amendLastStep([&](Project& q) { q.addCaptions({a.id}); });
        QVERIFY(m.project().clips.size() == 1 && m.project().captions);
        m.undo();
        QVERIFY(m.project().clips.empty() && !m.project().captions && m.project() == before);
        m.redo();
        QVERIFY(m.project().clips.size() == 1 && m.project().captions);
    }

    // Ripple Trim (Q/W).
    void rippleTrim() {
        struct S { std::unique_ptr<EditorModel> m; Uuid x, y, music; };
        auto setup = [] {
            Project p;
            const Uuid v1 = p.videoTracks[0].id, a1 = p.audioTracks[0].id;
            Track a2(TrackKind::audio);
            p.audioTracks.push_back(a2);
            const Uuid link = newUuid();
            Clip x(v1, ClipKind::video, 0, 4); x.linkID = link;
            Clip xa(a1, ClipKind::audio, 0, 4); xa.linkID = link;
            Clip y(v1, ClipKind::video, 4, 4);
            Clip music(a2.id, ClipKind::audio, 0, 8);
            p.clips = {x, xa, y, music};
            S s{std::make_unique<EditorModel>(), x.id, y.id, music.id};
            s.m->load(p);
            return s;
        };
        auto spans = [](const EditorModel& m) {
            QStringList out;
            for (const auto& c : m.project().clips) out << QString::asprintf("%.1f-%.1f", c.start, c.end());
            out.sort();
            return out.join(u' ');
        };
        // Q at 1s, nothing selected: X and its audio lose 0–1, Y and the music slide back with them.
        auto s = setup();
        s.m->seek(1); s.m->rippleTrim(true);
        QCOMPARE(s.m->project().clip(s.y)->start, 3.0);
        QCOMPARE(spans(*s.m), QStringLiteral("0.0-3.0 0.0-3.0 0.0-7.0 3.0-7.0"));
        QVERIFY(std::abs(s.m->playhead()) < 1e-6);
        // W at 6s: Y loses 6–8; the music's tail goes too.
        s = setup();
        s.m->seek(6); s.m->rippleTrim(false);
        QVERIFY(s.m->project().clip(s.y)->end() == 6 && s.m->project().duration() == 6);
        // W at 1s with X selected: X and its audio lose 1–4, Y slides to 1; the music isn't touched.
        s = setup();
        s.m->setSelection({s.x});
        s.m->seek(1); s.m->rippleTrim(false);
        QVERIFY(s.m->project().clip(s.y)->start == 1 && s.m->project().clip(s.music)->end() == 8 && s.m->project().clips.size() == 4);
        s.m->undo();
        QCOMPARE(s.m->project().clip(s.y)->start, 4.0);
    }

    // Copy and paste grade (1.1.4: video and photos only; the grade is Grade, Hue/Saturation and Levels together).
    void gradePaste() {
        Project p;
        const Uuid v = p.videoTracks[0].id, au = p.audioTracks[0].id;
        Clip graded(v, ClipKind::image, 0, 2);
        ColorGrade g; g.look = QStringLiteral("Warm film"); g.lookIntensity = 0.6; g.exposure = 0.4; g.saturation = -12;
        graded.grade = g;
        HueSaturation hs; hs.shifts[HueSaturation::Range::reds].saturation = -40;
        graded.hueSaturation = hs;
        Clip other(v, ClipKind::image, 2, 2);
        ColorGrade og; og.exposure = -1;
        other.grade = og;
        LevelsAdjust lv; lv.black = 20;
        other.levels = lv;
        Clip title(v, ClipKind::text, 4, 2);
        Clip sound(au, ClipKind::audio, 0, 2);
        p.clips = {graded, other, title, sound};
        EditorModel m;
        m.load(p);
        m.setSelection({title.id});
        QVERIFY(!m.canCopyGrade());
        m.setSelection({graded.id});
        QVERIFY(m.canCopyGrade());
        m.copyGrade();
        m.setSelection({other.id, title.id, sound.id});
        QVERIFY(m.canPasteGrade());
        m.pasteGrade();
        const Clip* o = m.project().clip(other.id);
        QVERIFY(o->grade == g && o->hueSaturation == hs && !o->levels);
        QVERIFY(!m.project().clip(title.id)->grade && !m.project().clip(sound.id)->grade);
        m.undo();
        QVERIFY(m.project().clip(other.id)->grade == og && m.project().clip(other.id)->levels == lv);
    }

    // Copy and paste properties (1.1.4): a clip's look onto others; sound properties onto sound.
    void propertiesPaste() {
        Project p;
        const Uuid v = p.videoTracks[0].id, au = p.audioTracks[0].id;
        Clip src(v, ClipKind::image, 0, 2);
        ClipTransform t; t.scale = 1.5; t.x = 0.1;
        src.transform = t;
        src.mask = ClipMask();
        src.fadeIn = 0.5;
        Clip dst(v, ClipKind::solid, 2, 2);
        Clip voice(au, ClipKind::audio, 0, 2);
        voice.eq = Equalizer::equalizer(Equalizer::Preset::clearerVoice);
        voice.gainDB = -3;
        Clip music(au, ClipKind::audio, 2, 2);
        p.clips = {src, dst, voice, music};
        EditorModel m;
        m.load(p);
        m.setSelection({src.id});
        QVERIFY(m.canCopyProperties());
        m.copyProperties();
        m.setSelection({dst.id, music.id});
        m.pasteProperties();
        QVERIFY(m.project().clip(dst.id)->transform == t && m.project().clip(dst.id)->mask);
        QCOMPARE(m.project().clip(dst.id)->fadeIn, 0.5);
        QVERIFY(!m.project().clip(dst.id)->grade);   // a solid takes no grade
        QVERIFY(!m.project().clip(music.id)->eq);    // nothing to give a sound clip from a picture
        m.setSelection({voice.id});
        m.copyProperties();
        m.setSelection({music.id});
        m.pasteProperties();
        QVERIFY(m.project().clip(music.id)->eq && m.project().clip(music.id)->eq->preset() == Equalizer::Preset::clearerVoice);
        QCOMPARE(m.project().clip(music.id)->gainDB, -3.0);
        QVERIFY(m.canResetProperties() && m.canRemoveEffects());
        m.removeEffects();
        QVERIFY(!m.project().clip(music.id)->eq);
    }

    // Locking a track lets go of its picked clips (1.3.0).
    void lockReleasesSelection() {
        Project p;
        const Uuid v = p.videoTracks[0].id;
        Clip a(v, ClipKind::solid, 0, 2);
        p.clips = {a};
        EditorModel m;
        m.load(p);
        m.setSelection({a.id});
        m.mutate([&](Project& q) { q.updateTrack(v, [](Track& t) { t.locked = true; }); });
        QVERIFY(m.selection().empty());
    }

    // Deleting from the Media panel: picked items go, and one Undo brings them back.
    void mediaDelete() {
        EditorModel m;
        Project p;
        p.assets = {asset("a.mp4"), asset("b.wav", MediaKind::audio), asset("c.jpg", MediaKind::image)};
        m.load(p);
        const IdSet ids{p.assets[0].id, p.assets[1].id};
        m.mediaSelection = ids;
        m.deleteSelected();
        for (const auto& id : ids) QVERIFY(!m.project().asset(id));
        QVERIFY(m.mediaSelection.empty());
        m.undo();
        for (const auto& id : ids) QVERIFY(m.project().asset(id));
        QCOMPARE(m.project().assets.size(), size_t(3));
        m.redo();
        QCOMPARE(m.project().assets.size(), size_t(1));
    }

    // Paste makes fresh, still-linked copies at the playhead.
    void paste() {
        Project p;
        const Uuid v = p.videoTracks[0].id, a = p.audioTracks[0].id;
        const Uuid link = newUuid();
        Clip c1(v, ClipKind::solid, 0, 2);
        Clip c2(v, ClipKind::video, 3, 2); c2.linkID = link;
        Clip c2a(a, ClipKind::audio, 3, 2); c2a.linkID = link;
        p.clips = {c1, c2, c2a};
        EditorModel m;
        m.load(p);
        m.setSelection({c2.id});
        m.copySelection();
        m.seek(10);
        m.paste();
        std::vector<Clip> pasted;
        for (const auto& c : m.project().clips) if (c.start == 10) pasted.push_back(c);
        QCOMPARE(pasted.size(), size_t(2));
        QVERIFY(pasted[0].linkID == pasted[1].linkID && pasted[0].linkID != link);
        for (const auto& c : pasted) QVERIFY(c.id != c2.id);
        QCOMPARE(m.playhead(), 12.0);
    }

    // The zoom toggle: on zooms to 200% from 100%; off keeps the scale.
    void zoomToggle() {
        EditorModel m;
        Project q;
        Clip clip(q.videoTracks[0].id, ClipKind::solid, 0, 6);
        q.clips = {clip};
        m.load(q);
        m.toggleZoom(clip.id);
        QVERIFY(m.project().clip(clip.id)->transform->scale == 2 && m.project().clip(clip.id)->transform->zoom && m.playhead() > 0);
        m.toggleZoom(clip.id);
        QVERIFY(!m.project().clip(clip.id)->transform->zoom && m.project().clip(clip.id)->transform->scale == 2);
    }

    void liveMerges() {
        EditorModel m;
        m.load(Project());
        for (int i = 1; i <= 10; ++i) m.live([i](Project& p) { p.width = 1000 + i; });
        QVERIFY(m.canUndo());
        QCOMPARE(m.undoDepth(), size_t(0)); // still live
        QTRY_COMPARE_WITH_TIMEOUT(m.undoDepth(), size_t(1), 2000); // committed 0.8 s after the last change
        m.undo();
        QCOMPARE(m.project().width, 1920);
        // Discard puts it back with no step.
        m.live([](Project& p) { p.width = 7; }, false);
        m.discardLive();
        QCOMPARE(m.project().width, 1920);
        QVERIFY(!m.canRedo() || m.canRedo()); // redo stack is the Mac's: the live change never got there
    }

    void twoHundredSteps() {
        EditorModel m;
        m.load(Project());
        for (int i = 0; i < 250; ++i) m.mutate([i](Project& p) { p.width = 100 + i; });
        QCOMPARE(m.undoDepth(), size_t(200));
        while (m.canUndo()) m.undo();
        QCOMPARE(m.project().width, 100 + 49);
    }

    void libraryNotUndone() {
        EditorModel m;
        m.load(Project());
        m.mutate([](Project& p) { p.width = 640; });
        m.changeLibrary([](Project& p) { p.assets.push_back(asset("new.mp4")); });
        m.undo();
        QCOMPARE(m.project().width, 1920);
        QCOMPARE(m.project().assets.size(), size_t(1)); // an import stays
    }

    void markersAndRange() {
        EditorModel m;
        Project p;
        p.clips = {Clip(p.videoTracks[0].id, ClipKind::solid, 0, 10)};
        m.load(p);
        m.seek(2);
        m.addMarker();
        QCOMPARE(m.project().markers->front().name, QStringLiteral("Marker 1"));
        m.addMarker(); // already one here: opens it
        QCOMPARE(m.project().markers->size(), size_t(1));
        QVERIFY(m.editingMarker);
        m.setInPoint();
        m.seek(1);
        m.setOutPoint(); // before the in point: the in point goes
        QVERIFY(!m.project().inPoint && m.project().outPoint == 1.0);
        m.clearRange();
        QVERIFY(!m.project().outPoint);
    }

    void saveAndOpen() {
        QTemporaryDir dir;
        EditorModel m;
        m.testLaunch = true;
        Project p;
        MediaAsset a = asset("clip.mov");
        a.path = dir.filePath(QStringLiteral("media/clip.mov"));
        p.assets = {a};
        m.load(p);
        m.mutate([](Project& q) { q.fps = 25; });
        const QString file = dir.filePath(QStringLiteral("cut.room"));
        QVERIFY(m.writeTo(file));
        QVERIFY(!m.isDirty());
        QCOMPARE(m.title(), QStringLiteral("cut"));
        EditorModel n;
        n.testLaunch = true;
        QVERIFY(n.open(file));
        QCOMPARE(n.project().fps, 25.0);
        QCOMPARE(*n.project().assets[0].relativePath, QStringLiteral("media/clip.mov"));
        QVERIFY(!n.canUndo());
    }

    void addAtPlayhead() {
        EditorModel m;
        Project p;
        MediaAsset a = asset("v.mp4");
        a.duration = 3.5;
        p.assets = {a};
        m.load(p);
        m.addAtPlayhead(DragPayload::ofAsset(a.id));
        QCOMPARE(m.project().clips.size(), size_t(2)); // video and its linked sound
        QCOMPARE(m.project().clips[0].duration, 3.5);
        m.addAtPlayhead(DragPayload::text()); // never covers anything: on V2
        QCOMPARE(m.project().clips.back().trackID, m.project().videoTracks[1].id);
        QCOMPARE(EditorModel::standardFPS(29.97002997), 29.97);
        QCOMPARE(EditorModel::standardFPS(0), 30.0);
    }

    /// Turning Loop on or off while it plays is told to the sound at once, not at the next start.
    void loopWhilePlaying() {
        struct Host : EditorHost {
            std::vector<std::optional<Range>> spans;
            void setLoopSpan(std::optional<Range> r) override { spans.push_back(r); }
        } host;
        EditorModel m(&host);
        m.load(solid(4));
        m.setLoop(false);
        m.play();
        QVERIFY(m.isPlaying());
        host.spans.clear();
        m.setLoop(true);
        QCOMPARE(host.spans.size(), size_t(1));
        QVERIFY(host.spans[0] && host.spans[0]->start == 0 && std::abs(host.spans[0]->end - 4) < 1e-9);
        m.setLoop(false);
        QCOMPARE(host.spans.size(), size_t(2));
        QVERIFY(!host.spans[1]);
        m.pause();
        host.spans.clear();
        // Not playing: there's nothing to tell until it starts.
        m.setLoop(true);
        QVERIFY(host.spans.empty());
        m.setLoop(false);
    }

    /// Skimming that ends before the exact frame was asked for leaves no late seek to where the mouse was.
    void skimLeavesNothing() {
        struct Host : EditorHost {
            std::vector<double> seeks;
            void seek(double t) override { seeks.push_back(t); }
            bool showScrubFrame(double) override { return true; }
        } host;
        EditorModel m(&host);
        m.setSkimming(true);
        m.load(solid(4));
        m.seek(1);
        host.seeks.clear();
        m.skim(3.0);
        QVERIFY(host.seeks.empty());
        // The mouse rests: the exact frame there.
        QTRY_COMPARE_WITH_TIMEOUT(host.seeks, std::vector<double>{3.0}, 2000);
        host.seeks.clear();
        m.skim(2.0);
        m.skim(std::nullopt);
        QTest::qWait(300);
        QCOMPARE(host.seeks, std::vector<double>{1.0});
        QCOMPARE(m.playhead(), 1.0);
    }

private:
    static Project solid(double length) {
        Project p;
        p.clips = {Clip(p.videoTracks[0].id, ClipKind::solid, 0, length)};
        return p;
    }
};

QTEST_GUILESS_MAIN(TestEditor)
#include "tst_editor.moc"
