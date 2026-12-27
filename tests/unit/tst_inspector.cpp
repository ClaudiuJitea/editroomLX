// The inspector, driven as a person would: picks clips, opens sections, drags the wheels and graphs with the
// mouse and types values, then checks the project and the undo history. With ER_SHOTS=<dir> it also saves a
// picture of each state, for comparing with the Mac by eye.
#include "ui/Controller.h"
#include "ui/InspectorGraphs.h"
#include "ui/InspectorPanel.h"
#include "ui/InspectorWidgets.h"
#include "ui/Theme.h"
#include "media/MediaStore.h"
#include <QApplication>
#include <QFile>
#include <QMouseEvent>
#include <QSettings>
#include <QStandardPaths>
#include <QLabel>
#include <QTest>
#include <QTimer>
#include <QMenu>
#include <cmath>

using namespace er;

class TestInspector : public QObject {
    Q_OBJECT
    std::unique_ptr<Controller> c;
    std::unique_ptr<InspectorPanel> panel;
    Uuid video, text;

    EditorModel& m() { return c->model(); }
    const Clip& clip(const Uuid& id) { return *m().project().clip(id); }

    void settle() { for (int i = 0; i < 4; ++i) QCoreApplication::processEvents(); }

    void shot(const char* name) {
        const QString dir = qEnvironmentVariable("ER_SHOTS");
        if (dir.isEmpty()) return;
        settle();
        panel->grab().save(dir + u'/' + QLatin1String(name) + QStringLiteral(".png"));
    }

    template <class T> T* find(const std::function<bool(T*)>& pred = {}) {
        for (T* w : panel->findChildren<T*>()) if (w->isVisible() && (!pred || pred(w))) return w;
        return nullptr;
    }
    InspectorSection* section(const QString& title) {
        for (auto* s : panel->findChildren<InspectorSection*>()) {
            // The header paints the title; find it through the saved key it uses.
            if (s->property("title").toString() == title) return s;
        }
        return nullptr;
    }

    static void send(QWidget* w, QEvent::Type t, QPointF at, Qt::MouseButtons buttons) {
        QMouseEvent e(t, at, w->mapToGlobal(at), t == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(w, &e);
    }
    /// A press, a few moves with the button held, and a release.
    static void drag(QWidget* w, QPointF from, QPointF to) {
        send(w, QEvent::MouseButtonPress, from, Qt::LeftButton);
        for (int i = 1; i <= 6; ++i) send(w, QEvent::MouseMove, from + (to - from) * (i / 6.0), Qt::LeftButton);
        send(w, QEvent::MouseButtonRelease, to, Qt::NoButton);
    }
    static void click(QWidget* w, QPointF at) {
        send(w, QEvent::MouseButtonPress, at, Qt::LeftButton);
        send(w, QEvent::MouseButtonRelease, at, Qt::NoButton);
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QSettings().clear();
        const QString path = QStringLiteral(ER_TEST_MEDIA "/a_main.mp4");
        if (!QFile::exists(path)) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
        Theme::loadFonts();
        qApp->setStyleSheet(Theme::styleSheet());
        c = std::make_unique<Controller>();
        auto asset = c->media().importFile(path);
        QVERIFY(asset);
        m().changeLibrary([&](Project& p) { p.assets.push_back(*asset); });
        const Project& p = m().project();
        Clip v(p.videoTracks[0].id, ClipKind::video, 0, 4);
        v.assetID = asset->id;
        Clip t(p.videoTracks[1].id, ClipKind::text, 0, 3);
        t.text.string = QStringLiteral("Hello");
        video = v.id;
        text = t.id;
        m().mutate([&](Project& q) { q.clips.push_back(v); q.clips.push_back(t); });
        panel = std::make_unique<InspectorPanel>(*c);
        panel->resize(InspectorPanel::width, 1400);
        panel->show();
        settle();
    }

    void sequence() {
        m().setSelection({});
        settle();
        QVERIFY(section("Frame") && section("Frame rate"));
        shot("inspector-sequence");
    }

    void gradeWheels() {
        m().setSelection({video});
        settle();
        // No Grade until it's added (the + at the top: Grade).
        QVERIFY(!section("Grade"));
        m().mutate([&](Project& p) { p.clips[*p.index(video)].grade = ColorGrade(); });
        settle();
        auto* grade = section("Grade");
        QVERIFY(grade);
        // Open as it's added; folding it is remembered.
        QVERIFY(!grade->collapsed());
        click(grade->findChild<QWidget*>(QStringLiteral("sectionHeader")), QPointF(20, 8));
        QVERIFY(grade->collapsed());
        QVERIFY(QSettings().value("inspector.collapsed.Grade").isValid());
        click(grade->findChild<QWidget*>(QStringLiteral("sectionHeader")), QPointF(20, 8));
        QVERIFY(!grade->collapsed());
        settle();
        auto* shadows = find<ColorWheel>();
        QVERIFY(shadows);
        const size_t before = m().undoDepth();
        const QPointF centre(shadows->width() / 2.0, ColorWheel::size / 2.0);
        drag(shadows, centre, centre + QPointF(20, 0));
        settle();
        QVERIFY(clip(video).grade);
        QVERIFY(clip(video).grade->shadows.x > 0.5);
        QCOMPARE(clip(video).grade->shadows.y, 0.0);
        QCOMPARE(m().undoDepth(), before + 1);
        shot("inspector-grade");
        // Double-click puts it back to neutral; the grade stays on the clip until it's removed.
        shadows = find<ColorWheel>();
        QVERIFY(shadows);
        QTest::mouseDClick(shadows, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
        settle();
        QVERIFY(clip(video).grade && clip(video).grade->isNeutral());
        m().mutate([&](Project& p) { p.clips[*p.index(video)].grade.reset(); });
        settle();
    }

    /// The trash that shows beside an effect's title while the pointer is over it, and the Recording menu of a clip whose
    /// file has several.
    void trashAndRecording() {
        m().setSelection({video});
        m().mutate([&](Project& p) { p.clips[*p.index(video)].grain = FilmGrain(); });
        settle();
        auto* grain = section("Grain");
        QVERIFY(grain);
        auto* trash = grain->findChild<TrashButton*>();
        QVERIFY(trash && !trash->isVisible());
        QCOMPARE(trash->toolTip(), QStringLiteral("Remove Grain"));
        QEnterEvent over(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
        QApplication::sendEvent(grain, &over);
        QVERIFY(trash->isVisible());
        const size_t before = m().undoDepth();
        trash->click();
        settle();
        QVERIFY(!clip(video).grain && !section("Grain"));
        QCOMPARE(m().undoDepth(), before + 1);
        // Playback isn't an effect: nothing to throw away.
        QVERIFY(section("Playback") && !section("Playback")->findChild<TrashButton*>());
        const auto file = c->media().importFile(QStringLiteral(ER_TEST_MEDIA "/recordings.mkv"));
        QVERIFY(file);
        m().changeLibrary([&](Project& p) { p.assets.push_back(*file); });
        Clip s(m().project().audioTracks[1].id, ClipKind::audio, 0, 2);
        s.assetID = file->id;
        m().mutate([&](Project& p) { p.clips.push_back(s); });
        m().setSelection({s.id});
        settle();
        auto menu = [&]() -> MenuField* {
            for (auto* f : section("Playback")->findChildren<MenuField*>()) if (f->toolTip().startsWith("Which of the file's recordings")) return f;
            return nullptr;
        };
        QVERIFY(menu());
        const auto choices = menu()->menu()->actions();
        QCOMPARE(choices.size(), 3);
        QCOMPARE(choices[0]->text(), QStringLiteral("Camera (mono)"));
        QCOMPARE(choices[1]->text(), QStringLiteral("Clip-on (stereo)"));
        QVERIFY(choices[0]->isChecked());
        choices[1]->trigger();
        settle();
        QCOMPARE(clip(s.id).recording, std::optional<int>(1));
        QVERIFY(menu()->menu()->actions()[1]->isChecked());
        m().undo();
        QVERIFY(!clip(s.id).recording);
        m().undo();
    }

    void effects() {
        // Added effects show as sections; a slider changes every picked clip that has the effect, as one step;
        // the eye turns one off, keeping its settings.
        m().setSelection({video});
        m().mutate([&](Project& p) {
            Clip& v = p.clips[*p.index(video)];
            v.mask = ClipMask();
            v.levels = LevelsAdjust();
            v.blend = ClipBlend();
            v.grain = FilmGrain();
            v.greenScreen = ChromaKey();
            v.hueSaturation = HueSaturation();
        });
        settle();
        for (const char* t : {"Mask", "Levels", "Blend", "Grain", "Green Screen", "Hue/Saturation"}) QVERIFY2(section(QLatin1String(t)), t);
        QVERIFY(!section("Equalizer"));
        // Levels' black line, dragged from on it to a quarter of the way.
        auto* graph = find<LevelsGraph>();
        QVERIFY(graph);
        const size_t before = m().undoDepth();
        drag(graph, QPointF(1, 30), QPointF(graph->width() / 4.0, 30));
        settle();
        QVERIFY(clip(video).levels->black > 50 && clip(video).levels->black < 80);
        QCOMPARE(m().undoDepth(), before + 1);
        shot("inspector-effects");
        // Green Screen's Blue.
        auto* seg = section("Green Screen")->findChild<Segments*>();
        QVERIFY(seg);
        click(seg, QPointF(seg->width() * 0.75, 10));
        settle();
        QVERIFY(clip(video).greenScreen->blue);
        // The eye beside Mask's title.
        auto* eye = section("Mask")->findChild<CaptionEye*>();
        QVERIFY(eye);
        eye->click();
        settle();
        QVERIFY(clip(video).mask && !clip(video).mask->on);
        // Levels' ⋯ menu, in the Mac's words: Copy Levels, Paste Levels, a divider, Reset, Remove Effect.
        GlyphMenuButton* more = nullptr;
        for (auto* b : section("Levels")->findChildren<GlyphMenuButton*>()) if (b->toolTip() == QLatin1String("Levels options")) more = b;
        QVERIFY(more);
        QStringList items;
        QTimer::singleShot(100, [&items] {
            if (auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                for (QAction* a : menu->actions()) items << (a->isSeparator() ? QStringLiteral("-") : a->text());
                menu->close();
            }
        });
        more->click();
        QCOMPARE(items, (QStringList{"Copy Levels", "Paste Levels", "-", "Reset", "Remove Effect"}));
        m().mutate([&](Project& p) {
            Clip& v = p.clips[*p.index(video)];
            v.mask.reset(); v.levels.reset(); v.blend.reset(); v.grain.reset(); v.greenScreen.reset(); v.hueSaturation.reset();
        });
        settle();
    }

    void transitionsForSeveral() {
        // Two clips that meet: one Transitions section for both, its In and Out on every cut either side; a change goes
        // to each. Two that don't meet anything: it says so.
        const Project& p = m().project();
        Clip a(p.videoTracks[0].id, ClipKind::solid, 10, 2), b(p.videoTracks[0].id, ClipKind::solid, 12, 2), d(p.videoTracks[0].id, ClipKind::solid, 14, 2);
        Clip lone(p.videoTracks[0].id, ClipKind::solid, 30, 2);
        m().mutate([&](Project& q) { q.clips.push_back(a); q.clips.push_back(b); q.clips.push_back(d); q.clips.push_back(lone); });
        m().setSelection({a.id, b.id});
        settle();
        QVERIFY(section("Transitions"));
        // In: into b (from a); Out: into b (from a) and into d (from b), b counted once.
        m().setTransitions(IdSet{b.id, d.id}, [](std::optional<Transition>& t) { t = Transition(); });
        settle();
        QVERIFY(clip(b.id).transitionIn && clip(d.id).transitionIn);
        m().setSelection({lone.id, text});
        settle();
        auto* s = section("Transitions");
        QVERIFY(s);
        bool said = false;
        for (auto* l : s->findChildren<QLabel*>()) said = said || l->text() == QLatin1String("None of these clips meet another on their track.");
        QVERIFY(said);
        m().mutate([&](Project& q) { std::erase_if(q.clips, [&](const Clip& x) { return x.id == a.id || x.id == b.id || x.id == d.id || x.id == lone.id; }); });
        m().setSelection({});
        settle();
    }

    void typedValue() {
        m().setSelection({video});
        settle();
        auto* fade = section("Fade");
        QVERIFY(fade);
        if (fade->collapsed()) click(fade->findChild<QWidget*>(QStringLiteral("sectionHeader")), QPointF(20, 8));
        settle();
        // The first number field in the Fade section is Fade In: type 1.5 and leave it.
        NumberField* field = nullptr;
        for (auto* f : fade->findChildren<NumberField*>()) if (f->isVisible()) { field = f; break; }
        QVERIFY(field);
        field->setFocus();
        field->selectAll();
        QTest::keyClicks(field, QStringLiteral("1.5s"));
        QTest::keyClick(field, Qt::Key_Return);
        settle();
        QVERIFY2(std::abs(clip(video).fadeIn - 1.5) < 1e-9, qPrintable(QString::number(clip(video).fadeIn)));
        // ↑ steps it to the next tenth. (The section was rebuilt: it's marked now that there's a fade.)
        field = nullptr;
        for (auto* f : section("Fade")->findChildren<NumberField*>()) if (f->isVisible()) { field = f; break; }
        QVERIFY(field);
        field->setFocus();
        QTest::keyClick(field, Qt::Key_Up);
        settle();
        QVERIFY(std::abs(clip(video).fadeIn - 1.6) < 0.02);
        field->clearFocus();
    }

    void speedRamp() {
        m().setSelection({video});
        settle();
        RampButton* ramp = nullptr;
        for (auto* b : panel->findChildren<RampButton*>()) if (b->isVisible() && b->toolTip().contains("Speed ramp")) ramp = b;
        QVERIFY(ramp);
        ramp->click();
        settle();
        QVERIFY(clip(video).isRamped());
        auto* graph = find<SpeedRampGraph>();
        QVERIFY(graph);
        shot("inspector-ramp");
        // The In shape (the default): its right dot sets where the ease ends and the speed it eases to. Pull it
        // up toward 200%.
        const double h = SpeedRampGraph::graphHeight, w = graph->width() - 16;
        auto y = [h](double v) { return 6 + (h - 12) * (1 - (std::log(v) - std::log(0.1)) / (std::log(10) - std::log(0.1))); };
        const QPointF dot(8 + 0.6 * w, 8 + y(0.5));
        const size_t before = m().undoDepth();
        drag(graph, dot, QPointF(8 + 0.6 * w, 8 + y(2)));
        settle();
        QVERIFY2(clip(video).speed > 1.5 && clip(video).speed < 2.5, qPrintable(QString::number(clip(video).speed)));
        QCOMPARE(m().undoDepth(), before + 1);
        QVERIFY(!m().showPlayheadTime());
        // Off again: the ramp goes, the speed stays.
        for (auto* b : panel->findChildren<RampButton*>()) if (b->isVisible() && b->toolTip().contains("Remove the speed ramp")) ramp = b;
        ramp->click();
        settle();
        QVERIFY(!clip(video).isRamped());
        QVERIFY(!find<SpeedRampGraph>());
        m().undo();
        m().undo();
        m().undo();
        settle();
    }

    void zoom() {
        m().setSelection({video});
        settle();
        auto* tr = section("Transform");
        QVERIFY(tr);
        if (tr->collapsed()) click(tr->findChild<QWidget*>(QStringLiteral("sectionHeader")), QPointF(20, 8));
        settle();
        RampButton* zoom = nullptr;
        for (auto* b : panel->findChildren<RampButton*>()) if (b->isVisible() && b->toolTip().startsWith("Zoom:")) zoom = b;
        QVERIFY(zoom);
        zoom->click();
        settle();
        QVERIFY(clip(video).transform && clip(video).transform->zoom);
        auto* graph = find<ZoomGraph>();
        QVERIFY(graph);
        shot("inspector-zoom");
        // The top line sets the Scale: drag it down toward the full frame.
        const ZoomMove z = *clip(video).transform->zoom;
        const double w = graph->width() - 16, len = clip(video).duration;
        const double midX = 8 + ((z.p2 / len) * w + w - 5) / 2;
        const double top = 3; // the graph's top while at 200%
        const double h = ZoomGraph::graphHeight;
        auto y = [&](double v) { return 6 + (h - 12) * (1 - std::log(v) / std::log(top)); };
        drag(graph, QPointF(midX, 8 + y(2)), QPointF(midX, 8 + y(1.5)));
        settle();
        const double s = clip(video).transform->scale;
        QVERIFY2(s > 1.3 && s < 1.7, qPrintable(QString::number(s)));
    }

    void axisMove() {
        // X's diamond animates X: a graph shows under it, its From typed in pixels.
        m().setSelection({video});
        settle();
        RampButton* xb = nullptr;
        for (auto* b : panel->findChildren<RampButton*>()) if (b->isVisible() && b->toolTip().startsWith("Animate X")) xb = b;
        QVERIFY(xb);
        xb->click();
        settle();
        QVERIFY(clip(video).transform && clip(video).transform->xMove);
        auto* graph = find<AxisGraph>();
        QVERIFY(graph);
        shot("inspector-axis");
        auto* from = graph->findChild<QLineEdit*>();
        QVERIFY(from);
        from->setFocus();
        from->selectAll();
        QTest::keyClicks(from, QStringLiteral("40"));
        QTest::keyClick(from, Qt::Key_Return);
        settle();
        const ClipTransform t = *clip(video).transform;
        const double px = (t.fills() ? -1 : 1) * t.xMove->from * m().project().width;
        QVERIFY2(std::abs(px - 40) < 0.6, qPrintable(QString::number(px)));
        RampButton* off = nullptr;
        for (auto* b : panel->findChildren<RampButton*>()) if (b->isVisible() && b->toolTip() == QLatin1String("Remove the X animation")) off = b;
        QVERIFY(off);
        off->click();
        settle();
        QVERIFY(!clip(video).transform || !clip(video).transform->xMove);
    }

    void textClip() {
        m().setSelection({text});
        settle();
        QVERIFY(section("Text"));
        auto* edit = find<QPlainTextEdit>([](QPlainTextEdit* e) { return !qobject_cast<CaptionTextField*>(e); });
        QVERIFY(edit);
        edit->setFocus();
        edit->moveCursor(QTextCursor::End);
        QTest::keyClicks(edit, QStringLiteral(" there"));
        settle();
        QCOMPARE(clip(text).text.string, QStringLiteral("Hello there"));
        // Still the same field (it isn't rebuilt under the typing).
        QVERIFY(edit->hasFocus());
        // Typed in the middle: the caret stays there, letter after letter.
        QTextCursor in = edit->textCursor();
        in.setPosition(5);
        edit->setTextCursor(in);
        for (const QChar ch : QStringLiteral(", you")) {
            QTest::keyClicks(edit, QString(ch));
            settle();
        }
        QCOMPARE(clip(text).text.string, QStringLiteral("Hello, you there"));
        QCOMPARE(edit->textCursor().position(), 10);
        // Changed from elsewhere (undo, an AI app): the box follows, and the caret keeps its place.
        m().mutate([&](Project& p) { for (auto& c : p.clips) if (c.id == text) c.text.string = QStringLiteral("Hello, all of you there"); });
        settle();
        QCOMPARE(edit->toPlainText(), QStringLiteral("Hello, all of you there"));
        QCOMPARE(edit->textCursor().position(), 10);
        shot("inspector-text");
    }
};

QTEST_MAIN(TestInspector)
#include "tst_inspector.moc"
