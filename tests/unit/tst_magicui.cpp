// The Magic panel, button and note, as MagicPopover.swift and ContentView's MagicButton: the heading for an edit or for
// none, the prompt pointing at the selected clips, Ideas and History, ↑/↓ bringing back prompts, the setup steps (get
// it, connect it), Make it closing the panel and starting the run; the button's faces and tooltips; the note after a
// run with Undo and Done, and the failure alert.
#include "mcp/AgentPresence.h"
#include "mcp/LocalMagic.h"
#include "mcp/MCPServer.h"
#include "mcp/MagicButton.h"
#include "mcp/MagicPopover.h"
#include "mcp/MagicShow.h"
#include "mcp/MentionField.h"
#include "ui/Alert.h"
#include "ui/Controller.h"
#include "ui/Theme.h"
#include <QAbstractButton>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace er;

class TestMagicUI : public QObject {
    Q_OBJECT
    std::unique_ptr<Controller> c;
    std::unique_ptr<MCPServer> server;
    QTemporaryDir home;
    QByteArray path;
    MediaAsset video;
    static QString clip(const char* n) { return QStringLiteral(ER_TEST_MEDIA "/") + QLatin1String(n); }
    void settle(int n = 8) { for (int i = 0; i < n; ++i) { QCoreApplication::processEvents(); QTest::qWait(5); } }
    void shot(QWidget* w, const char* name) {
        const QString d = qEnvironmentVariable("ER_SHOTS");
        if (d.isEmpty()) return;
        settle();
        w->grab().save(d + u'/' + QLatin1String(name) + QStringLiteral(".png"));
    }
    void edit(bool withClip) {
        c->model().mutate([&](Project& p) {
            p.clips.clear();
            if (withClip) {
                Clip v(p.videoTracks[0].id, ClipKind::video, 0, 2);
                v.assetID = video.id;
                p.clips.push_back(v);
            }
        });
        c->model().setSelection({});
    }
    QString label(QWidget* root, const char* name) {
        auto* l = root->findChild<QLabel*>(QLatin1String(name));
        return l ? l->text() : QString();
    }
    /// Claude Code installed (the fake one) and Editroom added to it, or not.
    void claude(bool installed, bool connected) {
        qputenv("PATH", installed ? QByteArray(ER_TEST_DATA "/fake-agents:") + path : QByteArray("/nonexistent"));
        QFile f(home.path() + QStringLiteral("/.claude.json"));
        if (connected) {
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{\"mcpServers\":{\"editroom\":{\"type\":\"http\"}}}");
            f.close();
        } else {
            f.remove();
        }
    }
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        QSettings().clear();
        Theme::loadFonts();
        Theme::apply();
        path = qgetenv("PATH");
        // A home of its own, for the AI apps' settings; fonts keep their cache (rebuilding it takes a minute).
        if (qEnvironmentVariableIsEmpty("XDG_CACHE_HOME")) qputenv("XDG_CACHE_HOME", QDir::homePath().toUtf8() + "/.cache");
        qputenv("HOME", home.path().toUtf8());
        c = std::make_unique<Controller>();
        server = std::make_unique<MCPServer>(*c);
        auto v = c->media().importFile(clip("sdr_h264.mp4"));
        QVERIFY(v);
        video = *v;
        c->model().changeLibrary([&](Project& p) { p.assets = {video}; });
    }

    void wrapping() {
        QCOMPARE(MagicPopover::wrapped(QStringLiteral("Make it shorter")), QStringLiteral("Make it shorter"));
        const QString two = MagicPopover::wrapped(QStringLiteral("Make a fast 30 second highlight cut to the beat of the music please"));
        QCOMPARE(two.count(u'\n'), 1);
        const QString cut = MagicPopover::wrapped(QString(QStringLiteral("word ")).repeated(40));
        QCOMPARE(cut.count(u'\n'), 1);
        QVERIFY(cut.endsWith(QStringLiteral("…")));
        for (const QString& line : cut.split(u'\n')) QVERIFY(line.size() <= 34);
    }

    void recalling() {
        std::vector<MagicHistoryEntry> h(3);
        h[0].text = QStringLiteral("newest");
        h[1].text = QStringLiteral("middle");
        h[2].text = QStringLiteral("oldest");
        QCOMPARE(*MagicPopover::recalled(h, QString(), true), QStringLiteral("newest"));
        QVERIFY(!MagicPopover::recalled(h, QString(), false));
        QCOMPARE(*MagicPopover::recalled(h, QStringLiteral("newest"), true), QStringLiteral("middle"));
        QCOMPARE(*MagicPopover::recalled(h, QStringLiteral("oldest"), true), QStringLiteral("oldest"));
        QCOMPARE(*MagicPopover::recalled(h, QStringLiteral("middle"), false), QStringLiteral("newest"));
        QCOMPARE(*MagicPopover::recalled(h, QStringLiteral("newest"), false), QString());
        // Something typed that isn't from history: the keys move the cursor.
        QVERIFY(!MagicPopover::recalled(h, QStringLiteral("my own words"), true));
        QVERIFY(!MagicPopover::recalled({}, QString(), true));
    }

    void ideas() {
        // With an edit: Improve, Create and Sound; with none, Create and Sound.
        auto ai = MagicPopover::ideas(false, true);
        QCOMPARE(ai.size(), size_t(3));
        QCOMPARE(ai[0].first, QStringLiteral("Improve"));
        QCOMPARE(ai[0].second.front().name, QStringLiteral("Tighten it"));
        QCOMPARE(ai[2].second.front().name, QStringLiteral("Find music"));
        QCOMPARE(MagicPopover::ideas(false, false).front().first, QStringLiteral("Create"));
        const auto local = MagicPopover::ideas(true, true);
        QCOMPARE(local[1].second.front().prompt, QStringLiteral("Make a new quick cut of the best moments, to the beat."));
        QCOMPARE(local[2].second.front().name, QStringLiteral("Even out levels"));
    }

    /// The Mac's list for Claude: Opus 5.6 first (what's used unless another is picked), the previous Opus still there.
    void claudeModels() {
        const auto list = MagicAgent(*c, *server).models(MagicAgent::Kind::claude);
        QCOMPARE(list.size(), size_t(5));
        QCOMPARE(list[0].id, QStringLiteral("claude-opus-5-6"));
        QCOMPARE(list[0].name, QStringLiteral("Opus 5.6"));
        QCOMPARE(list[0].defaultEffort, QStringLiteral("medium"));
        QCOMPARE(list[1].id, QStringLiteral("claude-opus-5-5"));
    }

    void localPrompt() {
        QSettings().setValue(QStringLiteral("magicTabsShown"), QStringList{QStringLiteral("claude"), QStringLiteral("local")});
        QSettings().setValue(QStringLiteral("magicTab"), QStringLiteral("local"));
        MagicAgent agent(*c, *server);
        edit(false);
        {
            MagicPopover pop(*c, agent);
            pop.show();
            settle();
            QCOMPARE(pop.tab(), QStringLiteral("local"));
            QCOMPARE(label(&pop, "magicHeading"), QStringLiteral("What should it make?"));
            QVERIFY(pop.findChild<QAbstractButton*>(QStringLiteral("magicIdeas")));
            QCOMPARE(pop.findChild<QAbstractButton*>(QStringLiteral("magicHistory"))->toolTip(), QStringLiteral("History"));
            QCOMPARE(pop.findChild<QPushButton*>(QStringLiteral("magicMake"))->text(), QStringLiteral("Make it"));
            QVERIFY(pop.findChildren<QLabel*>().size() > 0);
            bool plan = false;
            for (auto* l : pop.findChildren<QLabel*>()) plan |= l->text() == QLatin1String("On this computer");
            QVERIFY(plan);
            QVERIFY(pop.box()->placeholderText().startsWith(QStringLiteral("Describe the video you want")));
        }
        // With an edit and a clip selected, the prompt points at it.
        edit(true);
        c->model().setSelection({c->model().project().clips.front().id});
        MagicPopover pop(*c, agent);
        pop.show();
        settle();
        QCOMPARE(label(&pop, "magicHeading"), QStringLiteral("What should change?"));
        QCOMPARE(pop.box()->toPlainText(), QStringLiteral("@selected "));
        shot(&pop, "magic-local");
        // Typed text is kept while the panel is closed.
        pop.box()->setPlainText(QStringLiteral("make it fast"));
        QCOMPARE(agent.prompt, QStringLiteral("make it fast"));
        c->model().setSelection({});
    }

    void historyKeys() {
        QSettings().setValue(QStringLiteral("magicTab"), QStringLiteral("local"));
        MagicAgent agent(*c, *server);
        c->model().addMagicPrompt(QStringLiteral("older one"), QStringLiteral("local"));
        c->model().addMagicPrompt(QStringLiteral("newer one"), QStringLiteral("claude"));
        MagicPopover pop(*c, agent);
        pop.show();
        settle();
        pop.box()->setFocus();
        QTest::keyClick(pop.box(), Qt::Key_Up);
        QCOMPARE(pop.box()->toPlainText(), QStringLiteral("newer one"));
        QTest::keyClick(pop.box(), Qt::Key_Up);
        QCOMPARE(pop.box()->toPlainText(), QStringLiteral("older one"));
        QTest::keyClick(pop.box(), Qt::Key_Down);
        QTest::keyClick(pop.box(), Qt::Key_Down);
        QCOMPARE(pop.box()->toPlainText(), QString());
        // The History menu lists them, newest first; picking one fills the box.
        auto* history = pop.findChild<QAbstractButton*>(QStringLiteral("magicHistory"));
        bool listed = false;
        QTimer::singleShot(150, [&] {
            if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                listed = m->objectName() == QLatin1String("magicHistoryMenu");
                shot(m, "magic-history");
                m->close();
            }
        });
        history->click();
        QVERIFY(listed);
        // Ideas fill the box.
        auto* ideasButton = pop.findChild<QAbstractButton*>(QStringLiteral("magicIdeas"));
        QTimer::singleShot(150, [&] {
            if (auto* m = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                for (QAction* a : m->actions()) if (a->text() == QLatin1String("Tighten it")) { a->trigger(); break; }
                m->close();
            }
        });
        ideasButton->click();
        QCOMPARE(pop.box()->toPlainText(), QStringLiteral("Make it shorter and faster."));
    }

    void setupSteps() {
        QSettings().setValue(QStringLiteral("magicTab"), QStringLiteral("claude"));
        MagicAgent agent(*c, *server);
        claude(false, false);
        {
            MagicPopover pop(*c, agent);
            pop.show();
            settle();
            QCOMPARE(label(&pop, "magicSetupTitle"), QStringLiteral("Get Claude Code"));
        }
        claude(true, false);
        {
            MagicPopover pop(*c, agent);
            pop.show();
            settle();
            QCOMPARE(label(&pop, "magicSetupTitle"), QStringLiteral("Connect Claude"));
            QCOMPARE(pop.findChild<QPushButton*>(QStringLiteral("magicSetupButton"))->text(), QStringLiteral("Connect"));
            shot(&pop, "magic-connect");
            // Not connected: Make it does nothing.
            pop.go();
            QVERIFY(!agent.running());
        }
        claude(true, true);
        QVERIFY(agent.connected(MagicAgent::Kind::claude));
        // Editroom's connection closed to AI apps: not connected either.
        server->setEnabled(false);
        QVERIFY(!agent.connected(MagicAgent::Kind::claude));
        server->setEnabled(true);
        MagicPopover pop(*c, agent);
        pop.show();
        settle();
        QVERIFY(!pop.findChild<QLabel*>(QStringLiteral("magicSetupTitle")));
        auto* effort = pop.findChild<QAbstractButton*>(QStringLiteral("magicEffortChip"));
        QVERIFY(effort);
        QCOMPARE(effort->toolTip(), QStringLiteral("How hard Claude thinks: higher is slower and uses more of your plan"));
        QVERIFY(pop.box()->placeholderText().contains(QStringLiteral("Claude will make the best video it can")));
        shot(&pop, "magic-claude");
    }

    void buttonFaces() {
        MagicAgent agent(*c, *server);
        QWidget host;
        auto* button = new MagicButton(agent, &host);
        host.show();
        // No media: off, and says why.
        auto* empty = new Controller;
        button->setController(*empty);
        settle();
        QVERIFY(!button->isEnabled());
        QCOMPARE(button->toolTip(), QStringLiteral("Import some clips first"));
        button->setController(*c);
        edit(true);
        settle();
        QVERIFY(button->isEnabled());
        QCOMPARE(button->toolTip(), QStringLiteral("Magic: have Claude or ChatGPT edit, or make a quick cut"));
        QVERIFY(!button->working());
        QCOMPARE(button->worker(), QString());
        QSignalSpy open(button, &MagicButton::openRequested);
        button->click();
        QCOMPARE(open.count(), 1);
        delete button;
        delete empty;
    }

    void runAndNote() {
        // Make it: the panel closes, the prompt is kept in History, the run starts and the button follows it; when it
        // ends the note shows what Claude said, with Undo.
        QVERIFY(server->start());
        claude(true, true);
        QSettings().setValue(QStringLiteral("magicTab"), QStringLiteral("claude"));
        MagicAgent agent(*c, *server);
        QWidget host;
        auto* button = new MagicButton(agent, &host);
        button->setController(*c);
        host.resize(300, 60);
        host.show();
        edit(true);
        const size_t clips = c->model().project().clips.size();
        auto* pop = new MagicPopover(*c, agent, &host);
        pop->setAttribute(Qt::WA_DeleteOnClose);
        QPointer<MagicPopover> guard(pop);
        pop->popUp(button);
        settle();
        pop->box()->setPlainText(QStringLiteral("add a title"));
        QSignalSpy done(&agent, &MagicAgent::finished);
        pop->go();
        QCoreApplication::processEvents();
        // At once (the fake Claude is quick): it's running and the button says who.
        QVERIFY(agent.running());
        QVERIFY(button->working());
        QCOMPARE(button->worker(), QStringLiteral("Claude"));
        QCOMPARE(button->toolTip(), QStringLiteral("Stop Magic (esc)"));
        // (Gone already, or about to be: it deletes itself as it closes.)
        QVERIFY(!guard || !guard->isVisible());
        QCOMPARE(c->model().magicHistory().front().text, QStringLiteral("add a title"));
        QCOMPARE(agent.prompt, QString());
        settle();
        QVERIFY(!guard);
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 15000);
        QCOMPARE(c->model().project().clips.size(), clips + 1);
        QVERIFY(agent.detail().contains(QRegularExpression(QStringLiteral(" · \\d+s$"))));
        MagicNote* note = nullptr;
        QTRY_VERIFY((note = host.window()->findChild<MagicNote*>()) != nullptr);
        QCOMPARE(note->findChild<QLabel*>(QStringLiteral("magicNoteText"))->text(), QStringLiteral("I added a title at the start."));
        shot(note, "magic-note");
        // Undo closes the note and takes the edit back.
        note->findChild<QPushButton*>(QStringLiteral("magicNoteUndo"))->click();
        settle();
        QCOMPARE(c->model().project().clips.size(), clips);
        delete button;
    }

    void noteWithoutChange() {
        // Nothing changed: Done only; an empty answer says Done.
        MagicNote note(*c, std::nullopt, QString(), false, QStringLiteral("On this computer · 2s"));
        note.show();
        settle();
        QVERIFY(!note.findChild<QPushButton*>(QStringLiteral("magicNoteUndo")));
        QVERIFY(note.findChild<QPushButton*>(QStringLiteral("magicNoteDone")));
        QCOMPARE(note.findChild<QLabel*>(QStringLiteral("magicNoteText"))->text(), QStringLiteral("Done."));
        QCOMPARE(note.findChild<QLabel*>(QStringLiteral("magicNoteDetail"))->text(), QStringLiteral("On this computer · 2s"));
    }

    void presence() {
        // An AI app's cursor waits where its edit ended, with its name; its next edit takes it back from there.
        QWidget window;
        window.resize(400, 300);
        window.show();
        AgentPresence::park(QStringLiteral("Claude"), MagicShow::color(QStringLiteral("Claude")), QPointF(120, 80), &window);
        settle();
        QCOMPARE(AgentPresence::parked(), QStringList{QStringLiteral("Claude")});
        auto* overlay = window.findChild<QWidget*>(QStringLiteral("agentPresence"));
        QVERIFY(overlay && overlay->isVisible());
        QCOMPARE(overlay->size(), window.size());
        QVERIFY(overlay->testAttribute(Qt::WA_TransparentForMouseEvents));
        shot(&window, "agent-presence");
        QCOMPARE(AgentPresence::take(QStringLiteral("Claude")), std::optional<QPointF>(QPointF(120, 80)));
        QVERIFY(!AgentPresence::take(QStringLiteral("Claude")));
        QVERIFY(!AgentPresence::take(QStringLiteral("ChatGPT")));
        QVERIFY(AgentPresence::parked().isEmpty());
    }

    void failureAlert() {
        // A run that fails says so in an alert, "Claude couldn't make the edit", and no note.
        claude(false, true);
        MagicAgent agent(*c, *server);
        QWidget host;
        auto* button = new MagicButton(agent, &host);
        button->setController(*c);
        host.show();
        QString title;
        QTimer poll;
        connect(&poll, &QTimer::timeout, [&title] {
            for (QWidget* w : QApplication::topLevelWidgets())
                if (auto* a = qobject_cast<Alert*>(w); a && a->isVisible()) {
                    for (auto* l : a->findChildren<QLabel*>()) if (l->text().contains(QStringLiteral("couldn't"))) title = l->text();
                    a->reject();
                }
        });
        poll.start(50);
        agent.start(QStringLiteral("anything"), MagicAgent::Kind::claude);
        QTRY_VERIFY(!title.isEmpty());
        poll.stop();
        QCOMPARE(title, QStringLiteral("Claude couldn't make the edit"));
        QVERIFY(!host.findChild<MagicNote*>());
        delete button;
    }
};

QTEST_MAIN(TestMagicUI)
#include "tst_magicui.moc"
