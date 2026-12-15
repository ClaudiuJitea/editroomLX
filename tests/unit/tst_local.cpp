// Local Magic: LocalBrain reading requests, AutoPlanner and the Choreographer on made-up analyses (whole beats,
// cuts on the song's beats, ending on a bar), and a real run on the test clips: a new cut from the library, then
// the edit improved, each one undo step.
#include "mcp/LocalImprover.h"
#include "mcp/MagicAgent.h"
#include "analysis/LocalBrain.h"
#include <QFileInfo>
#include "mcp/LocalMagic.h"
#include "mcp/LocalPlanners.h"
#include "mcp/MentionField.h"
#include "mcp/MagicShow.h"
#include "mcp/MagicThinking.h"
#include "ui/TimelineCanvas.h"
#include <QListWidget>
#include "ui/Controller.h"
#include <QApplication>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTest>
#include <QElapsedTimer>

using namespace er;

namespace {
MediaAsset asset(const QString& name, MediaKind kind, double duration, bool audio = true) {
    MediaAsset a;
    a.id = newUuid();
    a.name = name;
    a.kind = kind;
    a.duration = duration;
    a.hasAudio = audio;
    a.width = 1920;
    a.height = 1080;
    return a;
}
ClipAnalysis analysis(double duration, double created, double quality) {
    ClipAnalysis a;
    a.duration = duration;
    a.created = created;
    for (double t = 0.125; t < duration; t += 0.25)
        a.samples.push_back({t, 0.45, 50 + quality * 100 * (0.5 + 0.5 * std::sin(t)), 0.01, 0.4 + quality * 0.2, 0, std::nullopt, std::nullopt});
    return a;
}
} // namespace

class TestLocal : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QSettings().clear();
    }

    void reading() {
        const auto none = [](const Uuid&) { return std::optional<SceneTags>(); };
        auto r = LocalBrain::recipe(QStringLiteral("make it 30 seconds, fast and black and white, vertical for tiktok"), {}, {}, false, none);
        QCOMPARE(r.seconds, std::optional<double>(30));
        QVERIFY(r.pace == LocalRecipe::Pace::fast);
        QCOMPARE(r.look, std::optional<QString>(QStringLiteral("Mono")));
        QVERIFY(r.frame == LocalRecipe::Frame::vertical);
        r = LocalBrain::recipe(QStringLiteral("slow motion please"), {}, {}, false, none);
        QCOMPARE(r.speed, std::optional<double>(0.5));
        QVERIFY(r.pace == LocalRecipe::Pace::unchanged);
        r = LocalBrain::recipe(QStringLiteral("no music, 1:30 long"), {}, {}, false, none);
        QVERIFY(r.music == LocalRecipe::Music::off);
        QCOMPARE(r.seconds, std::optional<double>(90));
        r = LocalBrain::recipe(QStringLiteral("use every clip, at least twelve shots"), {}, {}, false, none);
        QVERIFY(r.every && r.wholeLibrary);
        QCOMPARE(r.shots, std::optional<int>(12));
        r = LocalBrain::recipe(QStringLiteral("add a title saying \"Summer\" at the end"), {}, {}, false, none);
        QCOMPARE(r.title, std::optional<QString>(QStringLiteral("Summer")));
        QVERIFY(r.titleAtEnd);
        // Named media: "only IMG_1607".
        const auto a = asset(QStringLiteral("IMG_1607.MOV"), MediaKind::video, 10), b = asset(QStringLiteral("IMG_1608.MOV"), MediaKind::video, 10);
        r = LocalBrain::recipe(QStringLiteral("only use 1607"), {a, b}, {}, false, none);
        QCOMPARE(r.keepOnly, std::set<Uuid>{a.id});
        // Nothing Local can do.
        r = LocalBrain::recipe(QStringLiteral("what is the capital of France?"), {}, {}, false, none);
        QVERIFY(r.isEmpty());
        QVERIFY(LocalBrain::asksJudgement(QStringLiteral("should I add sound effects?")));
    }

    void plansToTheBeat() {
        Project p;
        std::vector<std::pair<MediaAsset, ClipAnalysis>> clips;
        for (int i = 0; i < 4; ++i) {
            auto a = asset(QStringLiteral("clip%1.mp4").arg(i), MediaKind::video, 20);
            p.assets.push_back(a);
            clips.push_back({a, analysis(20, 1000 + i, 0.3 + 0.2 * i)});
        }
        auto song = asset(QStringLiteral("song.wav"), MediaKind::audio, 60, true);
        p.assets.push_back(song);
        MusicAnalysis m;
        m.duration = 60;
        m.bpm = 120;
        for (double t = 0.2; t < 60; t += 0.5) { m.beats.push_back(t); m.energy.push_back(float(0.5 + 0.3 * std::sin(t / 4))); }
        m.barPhase = 0;
        auto d = AutoPlanner::decide(p, clips, std::make_pair(song, m));
        QVERIFY(d && !d->shots.empty() && d->music);
        // Every shot is whole beats long; the cut is whole bars.
        double total = 0;
        for (const auto& s : d->shots) {
            QVERIFY2(std::abs(std::round(s.duration / 0.5) - s.duration / 0.5) < 1e-6, qPrintable(QString::number(s.duration)));
            total += s.duration;
        }
        QVERIFY(std::abs(std::fmod(total + 1e-9, 2.0)) < 1e-6);
        // In the order filmed, never one clip twice in a row.
        for (size_t i = 1; i < d->shots.size(); ++i) QVERIFY(d->shots[i].asset.id != d->shots[i - 1].asset.id);
        // The plan builds it: shots butted on V1 from 0, the song on A3.
        auto plan = Choreographer::plan(p, *d);
        QVERIFY(plan);
        const Project out = plan->result();
        std::vector<Clip> v1;
        for (const auto& c : out.clips) if (c.trackID == out.videoTracks[0].id) v1.push_back(c);
        std::sort(v1.begin(), v1.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        QCOMPARE(v1.size(), d->shots.size());
        QCOMPARE(v1.front().start, 0.0);
        for (size_t i = 1; i < v1.size(); ++i) QVERIFY(std::abs(v1[i].start - v1[i - 1].end()) < 1.0 / 30 + 1e-9);
        QVERIFY(std::any_of(out.clips.begin(), out.clips.end(), [&](const Clip& c) { return c.assetID == song.id && c.trackID == out.audioTracks[2].id; }));
        // The same media gives the same cut.
        auto again = Choreographer::plan(p, *AutoPlanner::decide(p, clips, std::make_pair(song, m)));
        QCOMPARE(again->tasks.size(), plan->tasks.size());

        // Improving it: a shorter version, 8 seconds.
        std::map<Uuid, ClipAnalysis> analyses;
        for (const auto& [a, an] : clips) analyses.emplace(a.id, an);
        LocalRecipe shorter;
        shorter.seconds = 8;
        auto o = LocalImprover::plan(out, analyses, m, shorter);
        QVERIFY(o && !o->plan.tasks.empty());
        const Project improved = o->plan.result();
        double end = 0;
        for (const auto& c : improved.clips) if (c.trackID == improved.videoTracks[0].id) end = std::max(end, c.end());
        QVERIFY2(end < 12, qPrintable(QString::number(end) + " " + o->summary));
    }

    void runsOnTheTestClips() {
        const QString dir = QStringLiteral(ER_TEST_MEDIA);
        if (!QFile::exists(dir + QStringLiteral("/a_main.mp4"))) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
        Controller c;
        for (const char* f : {"a_main.mp4", "sdr_h264.mp4", "rotated_h264.mp4", "photo.jpg"})
            if (auto a = c.media().importFile(dir + u'/' + QLatin1String(f))) c.model().changeLibrary([&](Project& p) { p.assets.push_back(*a); });
        LocalMagic& local = LocalMagic::of(c);
        QSignalSpy spy(&local, &LocalMagic::finished);
        local.start(LocalRecipe{});
        QVERIFY(spy.wait(60000));
        QVERIFY2(spy.first().at(1).toBool(), qPrintable(spy.first().at(0).toString()));
        QVERIFY(spy.first().at(0).toString().startsWith(QStringLiteral("Made a ")));
        const size_t made = c.model().project().clips.size();
        QVERIFY(made > 0);
        // Again, with the edit there: improved (or left as it is), never a crash; one undo takes it back.
        local.run(QStringLiteral("make it black and white"));
        QVERIFY(spy.wait(60000));
        QTest::qWait(100);
        // Once: one note.
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.last().at(0).toString(), QStringLiteral("One look (Mono)."));
        {
            for (const auto& cl : c.model().project().clips)
                if (cl.kind == ClipKind::video || cl.kind == ClipKind::image) QCOMPARE(cl.grade->look, std::optional<QString>(QStringLiteral("Mono")));
            c.model().undo();
            QCOMPARE(c.model().project().clips.size(), made);
        }
    }

    /// A small edit: three shots butted on V1, each with its sound on A1.
    static Project threeShots(std::vector<MediaAsset>& assets) {
        Project p;
        double t = 0;
        for (const char* n : {"beach.mp4", "dog.mp4", "cake.mp4", "spare.mp4"}) {
            auto a = asset(QLatin1String(n), MediaKind::video, 10);
            p.assets.push_back(a);
            assets.push_back(a);
            if (QLatin1String(n) == QLatin1String("spare.mp4")) continue;
            const Uuid link = newUuid();
            Clip v(p.videoTracks[0].id, ClipKind::video, t, 3, 2);
            v.assetID = a.id;
            v.linkID = link;
            Clip s(p.audioTracks[0].id, ClipKind::audio, t, 3, 2);
            s.assetID = a.id;
            s.linkID = link;
            p.clips.push_back(v);
            p.clips.push_back(s);
            t += 3;
        }
        return p;
    }
    static std::vector<QString> order(const Project& p) {
        std::vector<Clip> v;
        for (const auto& c : p.clips) if (c.trackID == p.videoTracks[0].id) v.push_back(c);
        std::sort(v.begin(), v.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
        std::vector<QString> out;
        for (const auto& c : v) out.push_back(p.asset(c.assetID)->name);
        return out;
    }

    void planners() {
        std::vector<MediaAsset> as;
        const Project p = threeShots(as);
        const MagicPointers ptr{4.5, {}, std::nullopt};
        // Mentions and typed times.
        const auto found = MagicMention::find(QStringLiteral("put @cake in front of @beach.mp4, @playhead"), p.assets);
        QCOMPARE(found.size(), size_t(3));
        QCOMPARE(found[0].mention.id, as[2].id);
        QVERIFY(found[2].mention.kind == MagicMention::Kind::playhead);
        QCOMPARE(MagicMention::plain(QStringLiteral("trim @selected"), p.assets), QStringLiteral("trim the selected clips"));
        QCOMPARE(MagicMention::clock(72.4), QStringLiteral("1:12.4"));
        auto span = MagicTimes::span(QStringLiteral("between 0:05 and 0:07.5"), 30);
        QVERIFY(span && span->start == 5 && span->end == 7.5);
        QVERIFY(!MagicTimes::span(QStringLiteral("make it 5s to 8s"), 30));
        QVERIFY(MagicTimes::span(QStringLiteral("from 5s to 8s"), 30));
        // Reordering by name.
        auto moved = LocalPointed::reorder(QStringLiteral("put @cake in front of @beach"), p);
        QVERIFY(moved && moved->plan);
        QCOMPARE(order(moved->plan->result()), (std::vector<QString>{"cake.mp4", "beach.mp4", "dog.mp4"}));
        QCOMPARE(moved->said, QStringLiteral("Put cake.mp4 in front of beach.mp4."));
        // A title at the end.
        QVERIFY(LocalTitle::asks(QStringLiteral("add a title saying \"The End\" at the end"), p));
        auto title = LocalTitle::plan(QStringLiteral("add a title saying \"The End\" at the end"), 0, p);
        const Project titled = title.plan->result();
        const auto text = std::find_if(titled.clips.begin(), titled.clips.end(), [](const Clip& c) { return c.kind == ClipKind::text; });
        QVERIFY(text != titled.clips.end() && text->text.string == QStringLiteral("The End") && std::abs(text->end() - 9) < 0.05);
        // One more clip at the start: everything moves along.
        QVERIFY(LocalAdd::asks(QStringLiteral("add one more clip at the start"), p));
        auto added = LocalAdd::plan(QStringLiteral("add one more clip at the start"), QStringLiteral("add one more clip at the start"), ptr, p);
        QCOMPARE(order(added.plan->result()).front(), QStringLiteral("spare.mp4"));
        // Split at the playhead; end there.
        auto split = LocalPointed::plan(QStringLiteral("split at the playhead"), {}, ptr, p);
        QVERIFY(split && split->plan);
        QCOMPARE(split->plan->result().clips.size(), p.clips.size() + 2);
        auto ended = LocalPointed::plan(QStringLiteral("end it at the playhead"), {}, ptr, p);
        QVERIFY(std::abs(ended->plan->result().duration() - 4.5) < 0.05);
        // The selected clip taken out, gap closed.
        MagicPointers sel = ptr;
        sel.selected = {p.clips[2].id};
        auto removed = LocalPointed::plan(QStringLiteral("remove this clip"), {}, sel, p);
        QCOMPARE(order(removed->plan->result()), (std::vector<QString>{"beach.mp4", "cake.mp4"}));
        QVERIFY(std::abs(removed->plan->result().duration() - 6) < 0.05);
        // A slow-mo moment in the shot under the playhead.
        QVERIFY(LocalRamp::asks(QStringLiteral("add a slow-mo moment")));
        auto ramp = LocalRamp::plan(QStringLiteral("add a slow-mo moment"), ptr, p);
        QVERIFY(ramp.plan && ramp.said.startsWith(QStringLiteral("Slowed a moment in the shot to 50%")));
        // Pauses: one stretch of talk in the middle of each shot's file part.
        auto talk = [](const Uuid&) {
            Transcript t;
            t.words = {{2.8, 3.2, QStringLiteral("hello")}, {3.3, 3.6, QStringLiteral("there")}};
            return std::optional<Transcript>(t);
        };
        auto pauses = LocalSpeech::plan(p, std::nullopt, talk);
        QVERIFY2(pauses.plan, qPrintable(pauses.said));
        QVERIFY(pauses.plan->result().duration() < 3.5);
    }

    void mentionFolder() {
        // The Mac's MENTION FOLDER self-test: a folder in Media, with the folders inside it; two folders of the same name
        // told apart by their path; Magic and the AI apps told exactly which files it holds; "just this folder" and
        // `:only` for its own files.
        auto at = [](const QString& path) { MediaAsset a = asset(QFileInfo(path).fileName(), MediaKind::video, 5, false); a.path = path; return a; };
        Project p;
        const MediaAsset a = at("/tmp/er-shoot/Drone/a.mov"), b = at("/tmp/er-shoot/Drone/Day 2/b.mov");
        const MediaAsset c = at("/tmp/er-shoot/c.mov"), d = at("/tmp/er-other/Drone/d.mov");
        p.assets = {a, b, c, d};
        MediaFolder f1; f1.path = "/tmp/er-shoot";
        MediaFolder f2; f2.path = "/tmp/er-other";
        p.folders = std::vector<MediaFolder>{f1, f2};
        const auto folders = MagicMention::folderLabels(p);
        std::set<QString> names;
        for (const auto& f : folders) names.insert(f.name);
        QCOMPARE(names, (std::set<QString>{"er-shoot", "er-shoot / Drone", "Day 2", "er-other", "er-other / Drone"}));
        auto label = [&](const QString& path) { for (const auto& f : folders) if (f.path == path) return f; return MagicMention::FolderLabel{}; };
        const auto found = MagicMention::find("cut a promo from @folder:er-shoot / Drone please", p.assets, {}, {}, folders);
        QCOMPARE(found.size(), size_t(1));
        QVERIFY(found[0].mention == MagicMention::folder("/tmp/er-shoot/Drone", false));
        const auto drone = label("/tmp/er-shoot/Drone");
        QCOMPARE((std::set<Uuid>(drone.files.begin(), drone.files.end())), (std::set<Uuid>{a.id, b.id}));
        const auto day = MagicMention::find("use @folder:day 2", p.assets, {}, {}, folders);
        QVERIFY(day.size() == 1 && day[0].mention == MagicMention::folder("/tmp/er-shoot/Drone/Day 2", false));
        QCOMPARE(MagicMention::plain("use @folder:Day 2 now", p.assets, {}, {}, folders), QStringLiteral("use the files in the folder er-shoot / Drone / Day 2 (b.mov) now"));
        const MagicPointers none{0, {}, std::nullopt};
        auto idOf = [](const MediaAsset& x) { return x.id.toString(QUuid::WithoutBraces).toUpper(); };
        const QString told = MagicAgent::pointing(none, "use @folder:er-shoot / Drone", p).value_or(QString());
        QVERIFY(told.contains(idOf(a)) && told.contains(idOf(b)) && !told.contains(idOf(c)) && !told.contains(idOf(d)));
        QVERIFY2(told.contains("Directly in \"er-shoot / Drone\": a.mov") && told.contains("In \"er-shoot / Drone / Day 2\": b.mov"), qPrintable(told));
        // Only what's directly in it, when asked.
        for (const char* ask : {"@folder:footage use only the clips directly in this folder and make a 10s clip", "@folder:footage just this folder, not the subfolders",
                                "use @folder:footage but not the sub-folders", "@folder:footage top level only", "@folder:footage, not the folders inside it"})
            QVERIFY2(MagicMention::onlyDirect(QLatin1String(ask)), ask);
        for (const char* ask : {"@folder:footage use all the clips in this folder and make 10s clip", "make a promo from @folder:footage"})
            QVERIFY2(!MagicMention::onlyDirect(QLatin1String(ask)), ask);
        const auto shoot = label("/tmp/er-shoot");
        QCOMPARE(shoot.filesFor("use @folder:er-shoot only, no subfolders"), std::vector<Uuid>{c.id});
        QCOMPARE((std::set<Uuid>(shoot.files.begin(), shoot.files.end())), (std::set<Uuid>{a.id, b.id, c.id}));
        // Local: "use all the media directly in @folder:…" keeps to that folder's files.
        LocalRecipe local;
        LocalBrain::applyMedia(local, {c}, "unchanged", "use all the media directly in this folder and cut to 12s video", {c.id}, true, true);
        LocalRecipe asFiles;
        LocalBrain::applyMedia(asFiles, {c}, "unchanged", "use all the media and add @c.mov too", {c.id}, true);
        LocalRecipe shown;
        LocalBrain::applyMedia(shown, {c, d}, "only", "use all the footage in just this folder", {c.id}, false, true);
        QCOMPARE(local.keepOnly, std::set<Uuid>{c.id});
        QVERIFY(asFiles.keepOnly.empty());
        QCOMPARE(shown.keepOnly, std::set<Uuid>{c.id});
        // Asked for just the folder: the AI is told only its own files, and to leave the sub-folders out.
        const QString just = MagicAgent::pointing(none, "use all the media in just this folder @folder:er-shoot and make 10s video", p).value_or(QString());
        QVERIFY2(just.contains("ONLY the 1 library file") && just.contains(idOf(c)) && !just.contains(idOf(a)) && !just.contains(idOf(b))
                 && just.contains("2 files in its sub-folders"), qPrintable(just));
        // "@folder:…:only": the folder's own files without words about it; offered only where there are folders inside.
        const auto onlyFound = MagicMention::find("cut from @folder:er-shoot:only now", p.assets, {}, {}, folders);
        QVERIFY(onlyFound.size() == 1 && onlyFound[0].mention == MagicMention::folder("/tmp/er-shoot", true) && onlyFound[0].length == 21);
        const QString onlyTold = MagicAgent::pointing(none, "make a cut from @folder:er-shoot:only", p).value_or(QString());
        QVERIFY(onlyTold.contains("ONLY the 1 library file") && !onlyTold.contains(idOf(a)));
        QCOMPARE(MagicMention::plain("use @folder:er-shoot:only", p.assets, {}, {}, folders), QStringLiteral("use the files directly in the folder er-shoot (c.mov)"));
        QVERIFY(shoot.hasSubfolders() && !label("/tmp/er-shoot/Drone/Day 2").hasSubfolders());
        const auto dayOnly = MagicMention::find("@folder:Day 2:only", p.assets, {}, {}, folders);
        QVERIFY(dayOnly.size() == 1 && dayOnly[0].mention == MagicMention::folder("/tmp/er-shoot/Drone/Day 2", false));
    }

    void mentionField() {
        Controller c;
        auto a = asset(QStringLiteral("beach.mov"), MediaKind::video, 10);
        c.model().changeLibrary([&](Project& p) { p.assets.push_back(a); });
        MentionField f(c.model());
        f.show();
        f.setFocus();
        QApplication::setActiveWindow(&f);
        QTest::keyClicks(&f, QStringLiteral("cut @pl"));
        QVERIFY(f.listShown());
        QTest::keyClick(&f, Qt::Key_Return);
        QCOMPARE(f.toPlainText(), QStringLiteral("cut @playhead "));
        QVERIFY(!f.listShown());
        // @media: opens the files; a pick fills in the name.
        QTest::keyClicks(&f, QStringLiteral("and @media:"));
        QVERIFY(f.listShown());
        QTest::keyClick(&f, Qt::Key_Tab);
        QCOMPARE(f.toPlainText(), QStringLiteral("cut @playhead and @beach.mov "));
        // The options: "selected" is offered but greyed out with nothing selected.
        const auto o = MentionOption::list(QString(), c.model());
        QVERIFY(!o.empty() && o.front().name == QStringLiteral("selected") && !o.front().enabled);
        // Return with the list closed sends.
        QSignalSpy sent(&f, &MentionField::submitted);
        QTest::keyClick(&f, Qt::Key_Return);
        QCOMPARE(sent.count(), 1);
    }

    /// With a timeline on screen the cut is played by cursors, live, and is one undo step; Esc puts it all back.
    void cursorShow() {
        Controller c;
        std::vector<MediaAsset> as;
        const Project p = threeShots(as);
        c.model().mutate([&](Project& q) { q = p; });
        TimelineCanvas canvas(c);
        canvas.resize(1000, 300);
        canvas.show();
        QVERIFY(QTest::qWaitForWindowExposed(&canvas));
        auto moved = LocalPointed::reorder(QStringLiteral("swap @beach and @cake"), c.model().project());
        QVERIFY(moved && moved->plan);
        auto title = LocalTitle::plan(QStringLiteral("add a title"), 0, c.model().project());
        bool finished = false, over = false;
        MagicShow::play(c, *title.plan, [&](bool f) { finished = f; over = true; });
        QVERIFY(MagicShow::running());
        if (const QString dir = qEnvironmentVariable("ER_SHOTS"); !dir.isEmpty()) {
            QTest::qWait(250);
            canvas.window()->grab().save(dir + QStringLiteral("/magic-show.png"));
        }
        QTRY_VERIFY_WITH_TIMEOUT(over, 10000);
        QVERIFY(finished);
        QVERIFY(std::any_of(c.model().project().clips.begin(), c.model().project().clips.end(), [](const Clip& x) { return x.kind == ClipKind::text; }));
        QTRY_VERIFY(!MagicShow::running());
        c.model().undo();
        QCOMPARE(c.model().project().clips.size(), p.clips.size());
        // Stopped partway: nothing changed.
        over = false;
        MagicShow::play(c, *title.plan, [&](bool f) { finished = f; over = true; });
        QTest::qWait(60);
        MagicShow::stopAll();
        QVERIFY(over && !finished);
        QCOMPARE(c.model().project().clips.size(), p.clips.size());
    }

    /// Grades are made on cards over the Inspector: the card slides in, its sliders are dragged and its look picked,
    /// and the clip is graded only as the card leaves for it. The swarm's timeline ends fitted to the finished cut.
    /// An AI's show: a click or key skips to the end, its edit kept.
    void gradeCards() {
        Controller c;
        std::vector<MediaAsset> as;
        const Project p = threeShots(as);
        c.model().mutate([&](Project& q) { q = p; });
        QWidget window;
        window.resize(1300, 800);
        auto* inspector = new QWidget(&window);
        inspector->setObjectName(QStringLiteral("inspector"));
        inspector->setGeometry(980, 40, 320, 440);
        auto* canvas = new TimelineCanvas(c, &window);
        canvas->setGeometry(0, 500, 1300, 300);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(30);
        const Clip* first = nullptr;
        for (const auto& cl : c.model().project().clips) if (cl.kind == ClipKind::video && (!first || cl.start < first->start)) first = &cl;
        QVERIFY(first);
        const Uuid id = first->id;
        auto grade = [&](MagicGradeKey key, double to) {
            MagicEdit e;
            e.kind = MagicEdit::Kind::grade;
            e.clip = id;
            e.key = key;
            e.to = to;
            return e;
        };
        MagicEdit look;
        look.kind = MagicEdit::Kind::look;
        look.clip = id;
        look.text = QStringLiteral("Film print");
        MagicPlan plan{c.model().project(), {{look, {}, 0}, {grade(MagicGradeKey::exposure, 0.6), {}, 0.05}, {grade(MagicGradeKey::contrast, 20), {}, 0.1}}};
        const size_t undo = c.model().undoDepth();
        bool over = false, finished = false, sawCard = false, gradedEarly = false;
        MagicShow::play(c, plan, [&](bool f) { finished = f; over = true; });
        QVERIFY(MagicShow::running());
        QVERIFY(MagicShow::startZoom() > 0);
        QElapsedTimer guard;
        guard.start();
        while (!over && guard.elapsed() < 10000) {
            QTest::qWait(15);
            const auto shown = MagicShow::cardsShown();
            if (!shown.empty() && !sawCard) {
                sawCard = shown.front() == id;
                const Clip* now = c.model().project().clip(id);
                gradedEarly = now && now->grade && now->grade->exposure != 0;
                if (const QString dir = qEnvironmentVariable("ER_SHOTS"); !dir.isEmpty()) {
                    QTest::qWait(qEnvironmentVariableIntValue("ER_CARD_WAIT") > 0 ? qEnvironmentVariableIntValue("ER_CARD_WAIT") : 260);
                    window.grab().save(dir + QStringLiteral("/magic-grade-card.png"));
                }
            }
        }
        QVERIFY(over && finished);
        QVERIFY(sawCard);
        QVERIFY(!gradedEarly);
        const Clip* done = c.model().project().clip(id);
        QVERIFY(done && done->grade);
        QCOMPARE(done->grade->exposure, 0.6);
        QCOMPARE(done->grade->contrast, 20.0);
        QCOMPARE(done->grade->look, std::optional<QString>(QStringLiteral("Film print")));
        QCOMPARE(c.model().undoDepth(), undo + 1);
        // Zoomed out to the finished cut as the cursors went home.
        const double fit = (c.model().view().viewWidth - 80) / c.model().project().duration();
        QVERIFY(std::abs(c.model().view().pps - fit) < 0.5);
        QTRY_VERIFY(!MagicShow::running());
        c.model().undo();
        // An AI's edit: a key skips to the end and the edit stands.
        over = finished = false;
        MagicShow::play(c, plan, [&](bool f) { finished = f; over = true; }, MagicShow::Performer{QStringLiteral("Claude"), MagicShow::color(QStringLiteral("Claude"))});
        QVERIFY(MagicShow::running());
        QTest::qWait(30);
        QTest::keyClick(&window, Qt::Key_A);
        QTRY_VERIFY_WITH_TIMEOUT(over, 3000);
        QVERIFY(finished);
        QCOMPARE(c.model().project().clip(id)->grade->exposure, 0.6);
        QTRY_VERIFY(!MagicShow::running());
    }

    /// The cursors' touches: each says what it's doing ("Trim", "−6 dB", "Fade in", "✂ Cut", the title typed a letter at
    /// a time), a trim's edge follows the drag, the timeline lights what's held (the edge, the level, the fade handle,
    /// snap lines, the blade's line), a clip being placed is carried as its picture, and a transition is picked
    /// from a menu.
    void cursorTouches() {
        Controller c;
        std::vector<MediaAsset> as;
        const Project p = threeShots(as);
        Uuid titles;
        c.model().mutate([&](Project& q) { q = p; titles = q.addTrack(TrackKind::video); });
        QWidget window;
        window.resize(1300, 800);
        auto* canvas = new TimelineCanvas(c, &window);
        canvas->setGeometry(0, 500, 1300, 300);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(30);
        std::vector<const Clip*> v, a;
        for (const auto& cl : c.model().project().clips) (cl.kind == ClipKind::video ? v : a).push_back(&cl);
        QCOMPARE(v.size(), size_t(3));
        auto byStart = [](const Clip* x, const Clip* y) { return x->start < y->start; };
        std::sort(v.begin(), v.end(), byStart);
        std::sort(a.begin(), a.end(), byStart);
        MagicEdit trim;
        trim.kind = MagicEdit::Kind::trimTail;
        trim.ids = {v[2]->id};
        trim.from = v[2]->end();
        trim.to = v[2]->end() - 1.5;
        MagicEdit gain;
        gain.kind = MagicEdit::Kind::gain;
        gain.clip = a[0]->id;
        gain.from = 0;
        gain.to = -6;
        MagicEdit fade;
        fade.kind = MagicEdit::Kind::fadeIn;
        fade.clip = v[0]->id;
        fade.to = 0.8;
        MagicEdit blade;
        blade.kind = MagicEdit::Kind::blade;
        blade.ids = {v[1]->id};
        blade.at = v[1]->start + 1;
        blade.pieces = {{v[1]->id, newUuid()}};
        MagicEdit dissolve;
        dissolve.kind = MagicEdit::Kind::transition;
        dissolve.clip = v[1]->id;
        dissolve.transition.kind = TransitionKind::dissolve;
        Clip title(titles, ClipKind::text, 0, 2);
        title.text.string = QString();
        auto place = MagicEdit::place({title}, std::nullopt);
        MagicEdit typing;
        typing.kind = MagicEdit::Kind::type;
        typing.clip = title.id;
        typing.text = QStringLiteral("Hello");
        MagicPlan plan{c.model().project(), {{trim, {}, 0}, {gain, {}, 0.02}, {fade, {}, 0.04}, {blade, {}, 0.06}, {dissolve, {3}, 0.02}, {place, {}, 0.08}, {typing, {5}, 0}}};
        bool over = false, finished = false;
        QSet<QString> seen;
        bool midTrim = false, rightLit = false, gainLit = false, fadeLit = false, cutLine = false, snap = false, carried = false, menu = false;
        MagicShow::play(c, plan, [&](bool f) { finished = f; over = true; });
        QVERIFY(MagicShow::running());
        QElapsedTimer guard;
        guard.start();
        while (!over && guard.elapsed() < 15000) {
            QTest::qWait(10);
            for (const QString& tag : MagicShow::tags()) seen.insert(tag);
            if (!rightLit && canvas->magicMarks().right.size() && !qEnvironmentVariableIsEmpty("ER_SHOTS")) {
                QTest::qWait(90);
                window.grab().save(qEnvironmentVariable("ER_SHOTS") + QStringLiteral("/magic-touch-trim.png"));
            }
            const auto& m = canvas->magicMarks();
            rightLit |= m.right.count(trim.ids.front()) > 0;
            gainLit |= m.gain.count(*gain.clip) > 0;
            fadeLit |= m.fadeIn.count(*fade.clip) > 0;
            cutLine |= !m.cuts.empty();
            snap |= !m.snaps.empty();
            const QString shots = qEnvironmentVariable("ER_SHOTS");
            if (!carried && MagicShow::carrying() && !shots.isEmpty()) { QTest::qWait(120); window.grab().save(shots + QStringLiteral("/magic-touch-place.png")); }
            if (!menu && MagicShow::menuOpen() && !shots.isEmpty()) { QTest::qWait(140); window.grab().save(shots + QStringLiteral("/magic-touch-menu.png")); }
            carried |= MagicShow::carrying();
            menu |= MagicShow::menuOpen();
            if (const Clip* now = c.model().project().clip(trim.ids.front())) midTrim |= now->end() < trim.from - 0.05 && now->end() > trim.to + 0.05;
        }
        QVERIFY(over && finished);
        for (const char* want : {"Trim", "Fade in", "✂ Cut", "Dissolve", "Title", "Hello"}) QVERIFY2(seen.contains(QString::fromUtf8(want)), want);
        QVERIFY(seen.contains(QStringLiteral("−6 dB")));
        // Typed a letter at a time.
        QVERIFY(seen.contains(QStringLiteral("He|")) || seen.contains(QStringLiteral("Hel|")) || seen.contains(QStringLiteral("Hell|")));
        QVERIFY(midTrim);
        QVERIFY(rightLit && gainLit && fadeLit && cutLine && snap);
        QVERIFY(carried && menu);
        // Marks gone once it's over; the edit is one undo step.
        QVERIFY(canvas->magicMarks() == TimelineCanvas::MagicMarks{});
        QVERIFY(c.model().project().clip(title.id) && c.model().project().clip(title.id)->text.string == QLatin1String("Hello"));
        QVERIFY(c.model().project().clip(*dissolve.clip)->transitionIn);
        QCOMPARE(c.model().project().clip(*dissolve.clip)->transitionIn->kind, TransitionKind::dissolve);
        QTRY_VERIFY(!MagicShow::running());
    }

    /// The cursors' paths and pace: a swarm is stretched to last about seven seconds (a small edit isn't); a cursor
    /// swings out of the button on a curve, not a straight line.
    void cursorPaths() {
        Controller c;
        std::vector<MediaAsset> as;
        const Project p = threeShots(as);
        c.model().mutate([&](Project& q) { q = p; });
        QWidget window;
        window.resize(1300, 800);
        auto* canvas = new TimelineCanvas(c, &window);
        canvas->setGeometry(0, 500, 1300, 300);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QTest::qWait(30);
        std::vector<Uuid> ids;
        for (const auto& cl : c.model().project().clips) ids.push_back(cl.id);
        // A swarm's worth: a fade in and out and a level on every clip.
        MagicPlan many{c.model().project(), {}};
        for (const auto& id : ids) {
            MagicEdit in, out, gain;
            in.kind = MagicEdit::Kind::fadeIn;
            out.kind = MagicEdit::Kind::fadeOut;
            gain.kind = MagicEdit::Kind::gain;
            in.clip = out.clip = gain.clip = id;
            in.to = out.to = 0.4;
            gain.to = -3;
            many.tasks.push_back({in, {}, 0});
            many.tasks.push_back({out, {}, 0});
            many.tasks.push_back({gain, {}, 0});
        }
        QVERIFY(many.tasks.size() > 6);
        bool over = false;
        QElapsedTimer took;
        took.start();
        MagicShow::play(c, many, [&](bool) { over = true; });
        QVERIFY(MagicShow::running());
        const double planned = MagicShow::plannedLength(), wall = MagicShow::wallLength();
        QVERIFY2(planned < wall, qPrintable(QStringLiteral("%1 %2").arg(planned).arg(wall)));
        QVERIFY2(std::abs(wall - MagicShow::targetLength) < 0.25, qPrintable(QString::number(wall)));
        QTRY_VERIFY_WITH_TIMEOUT(over, 12000);
        QVERIFY2(took.elapsed() > 6000 && took.elapsed() < 9000, qPrintable(QString::number(took.elapsed())));
        const Project made = c.model().project();
        for (const auto& id : ids) QVERIFY(made.clip(id)->fadeIn > 0.39 && made.clip(id)->fadeOut > 0.39);
        QTRY_VERIFY(!MagicShow::running());

        // One edit: played as it is, the cursor's first trip a curve.
        c.model().undo();
        MagicEdit one;
        one.kind = MagicEdit::Kind::fadeIn;
        one.clip = ids.back();
        one.to = 0.5;
        over = false;
        MagicShow::play(c, MagicPlan{c.model().project(), {{one, {}, 0}}}, [&](bool) { over = true; });
        QCOMPARE(MagicShow::plannedLength(), MagicShow::wallLength());
        std::vector<QPointF> path;
        while (!over) {
            const auto at = MagicShow::cursorPositions();
            if (at.size() == 1) path.push_back(at.front());
            QTest::qWait(5);
        }
        QVERIFY(path.size() > 6);
        // Off the straight line from where it set out to where it took hold.
        const QPointF a = path.front();
        QPointF b = a;
        for (const auto& q : path) if (QLineF(a, q).length() > QLineF(a, b).length()) b = q;
        double off = 0;
        const QLineF chord(a, b);
        for (const auto& q : path) {
            const double cross = std::abs((b.x() - a.x()) * (q.y() - a.y()) - (b.y() - a.y()) * (q.x() - a.x()));
            off = std::max(off, cross / std::max(1.0, chord.length()));
        }
        QVERIFY2(off > 8, qPrintable(QString::number(off)));
        QTRY_VERIFY(!MagicShow::running());
    }

    /// The thinking scene: Looking, Analyzing, Thinking (with the cut sketched), the editor locked meanwhile; Esc
    /// cancels. Then a whole Local run through it: scene, sketch, cursors, one undo step.
    void thinkingScene() {
        const QString dir = QStringLiteral(ER_TEST_MEDIA);
        if (!QFile::exists(dir + QStringLiteral("/a_main.mp4"))) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
        Controller c;
        QWidget window;
        auto* canvas = new TimelineCanvas(c, &window);
        canvas->setGeometry(0, 0, 1000, 300);
        window.resize(1000, 300);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        // Outlines of the coming edit sit where its clips will be, on tracks it adds too (laid out as that project).
        {
            Project coming = c.model().project();
            const Uuid v3 = coming.addTrack(TrackKind::video);
            Clip onNew(v3, ClipKind::video, 1, 2);
            QVERIFY(!canvas->rect(onNew));
            const auto r = canvas->rect(onNew, coming);
            QVERIFY(r && r->width() > 1 && r->height() > 10);
        }
        MagicThinking* t = MagicThinking::begin(c, QStringLiteral("Local"), Qt::white);
        QVERIFY(t && MagicThinking::current() == t);
        QCOMPARE(t->stage(), MagicThinking::Stage::looking);
        t->analyze(std::nullopt);
        QCOMPARE(t->stage(), MagicThinking::Stage::analyzing);
        // Locked: a key on the timeline does nothing (the playhead stays).
        const double before = c.model().playhead();
        QTest::keyClick(canvas, Qt::Key_Right);
        QCOMPARE(c.model().playhead(), before);
        std::vector<MediaAsset> as;
        t->plan(threeShots(as));
        QCOMPARE(t->stage(), MagicThinking::Stage::thinking);
        if (const QString shots = qEnvironmentVariable("ER_SHOTS"); !shots.isEmpty()) {
            QTest::qWait(900);
            window.grab().save(shots + QStringLiteral("/magic-thinking.png"));
        }
        QTest::keyClick(canvas, Qt::Key_Escape);
        QTRY_VERIFY(!MagicThinking::current());

        for (const char* f : {"a_main.mp4", "sdr_h264.mp4", "rotated_h264.mp4"})
            if (auto a = c.media().importFile(dir + u'/' + QLatin1String(f))) c.model().changeLibrary([&](Project& p) { p.assets.push_back(*a); });
        LocalMagic& local = LocalMagic::of(c);
        QSignalSpy spy(&local, &LocalMagic::finished);
        local.start(LocalRecipe{});
        QVERIFY(MagicThinking::current());
        QVERIFY(spy.wait(30000));
        QVERIFY2(spy.first().at(1).toBool(), qPrintable(spy.first().at(0).toString()));
        QTRY_VERIFY_WITH_TIMEOUT(!MagicThinking::current() && !MagicShow::running(), 5000);
        QVERIFY(!c.model().project().clips.empty());
        c.model().undo();
        QVERIFY(c.model().project().clips.empty());
    }

    void localZoom() {
        // "@selected add zoom animation" zooms the selected shot (and adds no clip); "zoom in and out" at the
        // playhead; "1.5x" sets how far; "remove the zoom" takes it off and keeps the scale.
        Project p;
        Clip a(p.videoTracks[0].id, ClipKind::solid, 0, 4), b(p.videoTracks[0].id, ClipKind::solid, 4, 4);
        p.clips = {a, b};
        auto run = [](const QString& text, const MagicPointers& ptr, const Project& on) {
            const LocalOutcome o = LocalZoom::plan(text, ptr, on);
            return o.plan ? o.plan->result() : on;
        };
        QVERIFY(LocalZoom::asks(QStringLiteral("@selected add zoom animation")));
        QVERIFY(!LocalZoom::asks(QStringLiteral("add a clip at the end")));
        MagicPointers sel; sel.playhead = 6; sel.selected = {a.id};
        const Project selected = run(QStringLiteral("@selected add zoom animation"), sel, p);
        QCOMPARE(int(selected.clips.size()), 2);
        QVERIFY(selected.clip(a.id)->transform && selected.clip(a.id)->transform->zoom);
        QVERIFY(selected.clip(a.id)->transform->zoom->mode == ZoomMove::Mode::zoomIn);
        QCOMPARE(selected.clip(a.id)->transform->scale, 2.0);
        QVERIFY(!selected.clip(b.id)->transform);
        MagicPointers none; none.playhead = 6;
        const Project inOut = run(QStringLiteral("zoom in and out 1.5x"), none, p);
        QVERIFY(inOut.clip(b.id)->transform && inOut.clip(b.id)->transform->zoom->mode == ZoomMove::Mode::inOut);
        QCOMPARE(inOut.clip(b.id)->transform->scale, 1.5);
        QVERIFY(!inOut.clip(a.id)->transform);
        MagicPointers at; at.playhead = 1; at.selected = {a.id};
        const Project off = run(QStringLiteral("remove the zoom"), at, selected);
        QVERIFY(off.clip(a.id)->transform && !off.clip(a.id)->transform->zoom);
        QCOMPARE(off.clip(a.id)->transform->scale, 2.0);
    }
};

QTEST_MAIN(TestLocal)
#include "tst_local.moc"
