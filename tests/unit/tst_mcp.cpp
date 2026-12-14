// MCP: the handshake and the tool list (the Mac's 45), calling tools on a real project, errors in the
// Mac's words, and the HTTP transport (local only).
#include "mcp/MCPServer.h"
#include "engine/Transcripts.h"
#include "mcp/MagicAgent.h"
#include "mcp/MCPTools.h"
#include "model/Json.h"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QJsonObject>
#include <QDir>
#include <QThread>
#include <QTest>

using namespace er;

class TestMCP : public QObject {
    Q_OBJECT
    std::unique_ptr<Controller> c;
    std::unique_ptr<MCPServer> server;
    static QString clip(const char* n) { return QStringLiteral(ER_TEST_MEDIA "/") + QLatin1String(n); }

    QJsonObject call(const QString& tool, const QJsonObject& args) {
        return server->handle(QJsonObject{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/call"}, {"params", QJsonObject{{"name", tool}, {"arguments", args}}}}, {}).value("result").toObject();
    }
    QJsonValue result(const QJsonObject& r) {
        return QJsonDocument::fromJson(r.value("content").toArray().first().toObject().value("text").toString().toUtf8()).isObject()
            ? QJsonValue(QJsonDocument::fromJson(r.value("content").toArray().first().toObject().value("text").toString().toUtf8()).object())
            : QJsonValue(QJsonDocument::fromJson(r.value("content").toArray().first().toObject().value("text").toString().toUtf8()).array());
    }

private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        if (!QFile::exists(clip("a_main.mp4"))) QSKIP("Run scripts/make-test-clips.py --set tests/media first");
        c = std::make_unique<Controller>();
        server = std::make_unique<MCPServer>(*c);
    }

    void handshake() {
        auto init = MCPHandler::handshake(QJsonObject{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", QJsonObject{{"protocolVersion", "2025-03-26"}}}});
        QVERIFY(init);
        QCOMPARE(init->value("result").toObject().value("protocolVersion").toString(), QStringLiteral("2025-03-26"));
        QCOMPARE(init->value("result").toObject().value("serverInfo").toObject().value("name").toString(), QStringLiteral("editroom"));
        auto list = MCPHandler::handshake(QJsonObject{{"id", 2}, {"method", "tools/list"}});
        QCOMPARE(list->value("result").toObject().value("tools").toArray().size(), 45);
        QVERIFY(!MCPHandler::handshake(QJsonObject{{"id", 3}, {"method", "tools/call"}}));
        QCOMPARE(MCPServer::displayName("claude-code"), QStringLiteral("Claude"));
        QCOMPARE(MCPServer::displayName("my_agent"), QStringLiteral("My agent"));
    }

    void edits() {
        auto imported = call("import_media", QJsonObject{{"paths", QJsonArray{clip("a_main.mp4"), clip("b_tone.wav")}}});
        QVERIFY2(!imported.value("isError").toBool(), qPrintable(json::write(imported, false)));
        const QJsonArray assets = result(imported).toObject().value("imported").toArray();
        QCOMPARE(assets.size(), 2);
        const QString video = assets[0].toObject().value("id").toString();
        auto added = call("add_clip", QJsonObject{{"asset_id", video}, {"duration", 2.5}});
        QVERIFY(!added.value("isError").toBool());
        const QJsonArray clips = result(added).toObject().value("added").toArray();
        QCOMPARE(clips.size(), 2); // the video and its linked sound
        QCOMPARE(clips[0].toObject().value("track").toString(), QStringLiteral("V1"));
        QCOMPARE(clips[0].toObject().value("end").toDouble(), 2.5);
        const QString id = clips[0].toObject().value("id").toString();
        QVERIFY(!call("split_clip", QJsonObject{{"clip_id", id}, {"at", 1.0}}).value("isError").toBool());
        auto project = result(call("get_project", {})).toObject();
        QCOMPARE(project.value("clips").toArray().size(), 4);
        QCOMPARE(project.value("sequence").toObject().value("duration").toDouble(), 2.5);
        QVERIFY(!call("set_grade", QJsonObject{{"clip_id", id}, {"look", "Mono"}, {"exposure", 0.5}}).value("isError").toBool());
        QCOMPARE(c->model().project().clip(*json::parseUuid(id))->grade->look, std::optional<QString>("Mono"));
        // One undo step per call.
        QVERIFY(!call("history", QJsonObject{{"action", "undo"}}).value("isError").toBool());
        QVERIFY(!c->model().project().clip(*json::parseUuid(id))->grade);
        auto title = call("add_title", QJsonObject{{"text", "Hello"}, {"start", 0.5}});
        QVERIFY(!title.value("isError").toBool());
        QCOMPARE(result(title).toObject().value("added").toObject().value("track").toString(), QStringLiteral("V2"));
        // A frame of the cut.
        auto frame = call("get_frame", QJsonObject{{"time", 0.8}});
        QCOMPARE(frame.value("content").toArray()[0].toObject().value("mimeType").toString(), QStringLiteral("image/png"));
        QVERIFY(frame.value("content").toArray()[0].toObject().value("data").toString().size() > 1000);
        auto sheet = call("look_at_media", QJsonObject{{"asset_id", video}, {"frames", 4}});
        QCOMPARE(sheet.value("content").toArray()[0].toObject().value("mimeType").toString(), QStringLiteral("image/jpeg"));
        // Errors, in the Mac's words.
        auto bad = call("trim_clip", QJsonObject{{"clip_id", "nope"}});
        QVERIFY(bad.value("isError").toBool());
        QCOMPARE(bad.value("content").toArray()[0].toObject().value("text").toString(), QStringLiteral("No clip with id nope. get_project has them."));
        QCOMPARE(call("nonsense", {}).value("content").toArray()[0].toObject().value("text").toString(), QStringLiteral("No tool called nonsense."));
        auto marker = result(call("set_marker", QJsonObject{{"time", 1.0}, {"name", "Drop"}, {"color", "green"}})).toObject();
        QCOMPARE(marker.value("color").toString(), QStringLiteral("green"));
    }

    // A Magic run: the agent's edits go to a draft and land as one undo step when it finishes.
    void newTools() {
        // 1.3.7: effects, several titles at once, a track's label, animated pans, a range taken out.
        auto imported = call("import_media", QJsonObject{{"paths", QJsonArray{clip("a_main.mp4")}}});
        const QString video = result(imported).toObject().value("imported").toArray()[0].toObject().value("id").toString();
        auto added = result(call("add_clip", QJsonObject{{"asset_id", video}, {"start", 20.0}, {"duration", 2.0}})).toObject().value("added").toArray();
        const QString vid = added[0].toObject().value("id").toString();
        const Uuid vu = *json::parseUuid(vid);
        auto fx = call("set_effects", QJsonObject{{"clip_id", vid}, {"grain", QJsonObject{{"amount", 60}}}, {"blend", QJsonObject{{"mode", "overlay"}}},
                                                  {"hue_saturation", QJsonObject{{"range", "reds"}, {"saturation", -40}}}, {"equalizer", QJsonObject{{"preset", "clearer_voice"}}}});
        QVERIFY2(!fx.value("isError").toBool(), qPrintable(json::write(fx, false)));
        const QJsonObject out = result(fx).toArray().first().toObject();
        QCOMPARE(out.value("grain").toObject().value("amount").toDouble(), 60.0);
        QCOMPARE(out.value("blend").toObject().value("mode").toString(), QStringLiteral("overlay"));
        QCOMPARE(out.value("hue_saturation").toObject().value("ranges").toObject().value("reds").toObject().value("saturation").toDouble(), -40.0);
        // The equalizer went on the linked sound.
        const Clip* v = c->model().project().clip(vu);
        bool soundEq = false;
        for (const auto& x : c->model().project().clips) if (x.kind == ClipKind::audio && x.linkID == v->linkID && x.eq) soundEq = true;
        QVERIFY(soundEq);
        QVERIFY(!call("set_effects", QJsonObject{{"clip_id", vid}, {"grain", QJsonObject{{"remove", true}}}}).value("isError").toBool());
        QVERIFY(!c->model().project().clip(vu)->grain);
        QCOMPARE(call("set_effects", QJsonObject{{"clip_id", vid}, {"blend", QJsonObject{{"mode", "glow"}}}}).value("content").toArray()[0].toObject().value("text").toString().left(19),
                 QStringLiteral("No blend mode glow."));
        // A pan from the left edge to the middle over the clip.
        auto pan = result(call("set_transform", QJsonObject{{"clip_id", vid}, {"scale", 1.5}, {"x_from", -0.25}})).toArray().first().toObject();
        const QJsonObject xm = pan.value("transform").toObject().value("x_move").toObject();
        QCOMPARE(xm.value("mode").toString(), QStringLiteral("in"));
        QCOMPARE(xm.value("from").toDouble(), -0.25);
        QCOMPARE(xm.value("in").toArray()[1].toDouble(), 2.0);
        // Two titles styled alike, in one step.
        const QString t1 = result(call("add_title", QJsonObject{{"text", "One"}, {"start", 20.0}})).toObject().value("added").toObject().value("id").toString();
        const QString t2 = result(call("add_title", QJsonObject{{"text", "Two"}, {"start", 24.0}})).toObject().value("added").toObject().value("id").toString();
        const int undo = int(c->model().undoDepth());
        auto styled = call("set_title_style", QJsonObject{{"clip_ids", QJsonArray{t1, t2}}, {"shadow_blur", 20}, {"tracking", 5}});
        QVERIFY2(!styled.value("isError").toBool(), qPrintable(json::write(styled, false)));
        QCOMPARE(int(c->model().undoDepth()), undo + 1);
        for (const auto& t : result(styled).toArray()) {
            QCOMPARE(t.toObject().value("style").toObject().value("shadow").toObject().value("blur").toDouble(), 20.0);
            QCOMPARE(t.toObject().value("style").toObject().value("tracking").toDouble(), 5.0);
        }
        // Titles and solids aren't graded.
        QVERIFY(call("set_grade", QJsonObject{{"clip_id", t1}, {"exposure", 1}}).value("content").toArray()[0].toObject().value("text").toString().contains(QStringLiteral("set_title_style")));
        // A track's label.
        auto track = result(call("set_track", QJsonObject{{"track", "V1"}, {"label", "Main"}})).toObject();
        QCOMPARE(track.value("label").toString(), QStringLiteral("Main"));
        bool labelled = false;
        for (const auto& t : result(call("get_project", {})).toObject().value("tracks").toArray())
            if (t.toObject().value("name").toString() == QLatin1String("V1")) labelled = t.toObject().value("label").toString() == QLatin1String("Main");
        QVERIFY(labelled);
        // A range out of every track, everything after it moving up.
        const double end = c->model().project().duration();
        auto removed = call("remove_range", QJsonObject{{"start", 20.5}, {"end", 21.0}});
        QVERIFY2(!removed.value("isError").toBool(), qPrintable(json::write(removed, false)));
        QVERIFY(std::abs(c->model().project().duration() - (end - 0.5)) < 1e-6);
        QVERIFY(call("remove_range", QJsonObject{{"start", 3.0}, {"end", 2.0}}).value("isError").toBool());
    }

    void magicRun() {
        qputenv("PATH", QByteArray(ER_TEST_DATA "/fake-agents:") + qgetenv("PATH"));
        QVERIFY(server->start());
        MagicAgent agent(*c, *server);
        QSignalSpy done(&agent, &MagicAgent::finished);
        const size_t before = c->model().project().clips.size();
        const size_t undo = c->model().undoDepth();
        agent.start(QStringLiteral("add a title"), MagicAgent::Kind::claude);
        QVERIFY(agent.running());
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 15000);
        QCOMPARE(done.first().at(0).toString(), QStringLiteral("I added a title at the start."));
        QVERIFY(done.first().at(1).toBool());
        QCOMPARE(c->model().project().clips.size(), before + 1);
        QCOMPARE(c->model().undoDepth(), undo + 1);
        // The brief: the Mac's words, for this computer.
        const QString brief = MagicAgent::brief(QStringLiteral("make it fast"), c->model().project());
        QVERIFY(brief.startsWith(QStringLiteral("You're the editor in EditroomLX, the video editor open on this computer.")));
        QVERIFY(brief.contains(QStringLiteral("What they asked for: \"make it fast\"")));
    }

    void magicRunGemini() {
        // Gemini through Antigravity's CLI: the draft in its own folder's MCP settings, the answer pieced together
        // from the stream.
        qputenv("PATH", QByteArray(ER_TEST_DATA "/fake-agents:") + qgetenv("PATH"));
        QVERIFY(server->start());
        MagicAgent agent(*c, *server);
        QSignalSpy done(&agent, &MagicAgent::finished);
        const size_t before = c->model().project().clips.size();
        agent.start(QStringLiteral("add a title"), MagicAgent::Kind::gemini);
        QVERIFY(agent.running());
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 15000);
        QCOMPARE(done.first().at(2).toString(), QString());
        QCOMPARE(done.first().at(0).toString(), QStringLiteral("I added a title."));
        QCOMPARE(c->model().project().clips.size(), before + 1);
    }

    void antigravityConfig() {
        // Connecting adds `editroom` to Antigravity's MCP servers and keeps every other server and setting; Disconnect
        // takes out only that entry.
        QTemporaryDir home;
        const QByteArray was = qgetenv("HOME");
        qputenv("HOME", home.path().toUtf8());
        QDir().mkpath(home.path() + QStringLiteral("/.gemini/config"));
        QFile f(AgentConnect::antigravityConfig());
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{\"mcpServers\":{\"other\":{\"url\":\"http://x\"}},\"theme\":\"dark\"}");
        f.close();
        QVERIFY(!AgentConnect::antigravityConnected());
        QVERIFY(AgentConnect::connectAntigravity());
        QVERIFY(AgentConnect::antigravityConnected());
        auto read = [] { QFile g(AgentConnect::antigravityConfig()); g.open(QIODevice::ReadOnly); return QJsonDocument::fromJson(g.readAll()).object(); };
        QJsonObject j = read();
        QCOMPARE(j.value("theme").toString(), QStringLiteral("dark"));
        QVERIFY(j.value("mcpServers").toObject().contains("other"));
        QCOMPARE(j.value("mcpServers").toObject().value("editroom").toObject().value("args").toArray().first().toString(), QStringLiteral("--mcp"));
        QVERIFY(AgentConnect::disconnectAntigravity());
        j = read();
        QVERIFY(!j.value("mcpServers").toObject().contains("editroom") && j.value("mcpServers").toObject().contains("other"));
        qputenv("HOME", was);
        // Gemini's models carry their effort in the name Magic passes ("gemini-4-neon-medium").
        QCOMPARE(MagicAgent::name(MagicAgent::Kind::gemini), QStringLiteral("Gemini"));
        QCOMPARE(MagicAgent::kind(QStringLiteral("gemini")), std::optional<MagicAgent::Kind>(MagicAgent::Kind::gemini));
        // A sign-in that ran out is told apart from other failures, so Magic asks to sign in again.
        QVERIFY(MagicAgent::signInExpired(QStringLiteral("API Error: 401 OAuth access token has expired")));
        QVERIFY(MagicAgent::signInExpired(QStringLiteral("Not logged in · Please run /login")));
        QVERIFY(!MagicAgent::signInExpired(QStringLiteral("The clip is too short.")));
    }

    void codexConfig() {
        const QString toml = QStringLiteral("model = \"x\"\n\n[mcp_servers.editroom]\ncommand = \"a\"\n\n[mcp_servers.editroom.env]\nA = 1\n\n[other]\nb = 2\n\n");
        QCOMPARE(AgentConnect::removingEditroom(toml), QStringLiteral("model = \"x\"\n\n[other]\nb = 2"));
        QCOMPARE(AgentConnect::tomlString(QStringLiteral("a\"b\\c")), QStringLiteral("\"a\\\"b\\\\c\""));
    }

    void http() {
        QVERIFY(server->start());
        QTcpSocket s;
        s.connectToHost(QHostAddress::LocalHost, server->listeningPort());
        QVERIFY(s.waitForConnected(2000));
        const QByteArray body = R"({"jsonrpc":"2.0","id":7,"method":"initialize","params":{"clientInfo":{"name":"claude-code"}}})";
        s.write("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        QByteArray resp;
        connect(&s, &QTcpSocket::readyRead, this, [&] { resp += s.readAll(); });
        QTRY_VERIFY_WITH_TIMEOUT(resp.contains("\r\n\r\n{"), 5000);
        QVERIFY2(resp.startsWith("HTTP/1.1 200 OK"), resp.constData());
        QVERIFY(resp.contains("Mcp-Session-Id: "));
        QCOMPARE(server->clients().begin()->second.name, QStringLiteral("Claude"));
        // Web pages can't reach in.
        QTcpSocket w;
        w.connectToHost(QHostAddress::LocalHost, server->listeningPort());
        QVERIFY(w.waitForConnected(2000));
        w.write("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nOrigin: https://evil.example\r\nContent-Length: 2\r\n\r\n{}");
        QByteArray r2;
        connect(&w, &QTcpSocket::readyRead, this, [&] { r2 += w.readAll(); });
        QTRY_VERIFY_WITH_TIMEOUT(r2.contains("\r\n\r\n"), 5000);
        QVERIFY(r2.startsWith("HTTP/1.1 403"));
    }

    void busyWindow() {
        // The window stuck (here: asleep) doesn't leave an agent hanging: its hello is answered without it, within
        // the handshake wait; a tool it uses while stuck is turned down as busy, and isn't run.
        QVERIFY(server->start());
        QTcpSocket s;
        s.connectToHost(QHostAddress::LocalHost, server->listeningPort());
        QVERIFY(s.waitForConnected(2000));
        const QByteArray body = "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"initialize\",\"params\":{}}";
        s.write("POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
        QVERIFY(s.waitForBytesWritten(2000));
        QThread::msleep(MCPServer::handshakeWaitMs + 800); // the window doesn't run its events meanwhile
        QByteArray resp;
        while (s.waitForReadyRead(500)) resp += s.readAll();
        resp += s.readAll();
        QVERIFY2(resp.startsWith("HTTP/1.1 200 OK"), resp.constData());
        QVERIFY(resp.contains("\"serverInfo\""));
        QCoreApplication::processEvents(); // the window takes it late, and only notes it
        const QJsonObject busy = MCPServer::busyReply(QJsonObject{{"id", 3}, {"method", "tools/call"}, {"params", QJsonObject{{"name", "add_title"}}}});
        QVERIFY(busy.value("result").toObject().value("isError").toBool());
        QVERIFY(busy.value("result").toObject().value("content").toArray().first().toObject().value("text").toString().contains(QStringLiteral("add_title wasn't run")));
    }

    /// An agent captions what's said (whisper.cpp's JFK sample), and reads the transcript.
    void captionsFromSpeech() {
        if (!Transcripts::available()) QSKIP("No speech model: set EDITROOM_WHISPER_MODEL");
        auto imported = call("import_media", QJsonObject{{"paths", QJsonArray{QStringLiteral(ER_SOURCE "/third_party/whisper.cpp/samples/jfk.wav")}}});
        const QString id = result(imported).toObject().value("imported").toArray().first().toObject().value("id").toString();
        auto added = call("add_clip", QJsonObject{{"asset_id", id}});
        QVERIFY(!added.value("isError").toBool());
        const QString clip = result(added).toObject().value("added").toArray().first().toObject().value("id").toString();
        auto t = result(call("get_transcript", QJsonObject{{"asset_id", id}})).toObject();
        QCOMPARE(t.value("status").toString(), QStringLiteral("ready"));
        QVERIFY(!t.value("sentences").toArray().isEmpty());
        auto caps = call("set_captions", QJsonObject{{"clip_ids", QJsonArray{clip}}});
        QVERIFY2(!caps.value("isError").toBool(), qPrintable(json::write(caps, false)));
        const QJsonObject c = result(caps).toObject().value("captions").toObject();
        QVERIFY(c.value("count").toInt() > 2);
        auto found = result(call("search_media", QJsonObject{{"said", "your country"}})).toObject();
        bool saidIt = false;
        for (const auto& h : found.value("found").toArray()) if (!h.toObject().value("said").toArray().isEmpty()) saidIt = true;
        QVERIFY(saidIt);
    }

    void zoomTool() {
        // set_transform's zoom (in at 1s over 1.5s, framing the right side), reported by get_project, an out that ends
        // with the clip, and off keeping the scale; a mode it doesn't know is refused.
        Project p;
        Clip clip(p.videoTracks[0].id, ClipKind::solid, 0, 6);
        p.clips = {clip};
        c->model().load(p, {});
        const QString id = clip.id.toString(QUuid::WithoutBraces).toUpper();
        auto err = [](const QJsonObject& r) { return r.value("isError").toBool(); };
        QVERIFY(!err(call("set_transform", QJsonObject{{"clip_id", id}, {"zoom", "in"}, {"zoom_start", 1.0}, {"zoom_seconds", 1.5}, {"focus_x", 0.75}})));
        auto z = c->model().project().clip(clip.id)->transform;
        QVERIFY(z && z->zoom);
        QCOMPARE(z->scale, 2.0);
        QVERIFY(z->zoom->mode == ZoomMove::Mode::zoomIn);
        QCOMPARE(z->zoom->p1, 1.0);
        QCOMPARE(z->zoom->p2, 2.5);
        QVERIFY(std::abs(z->x + 0.5) < 1e-9);
        QVERIFY(!z->at(0));
        QCOMPARE(z->at(3)->scale, 2.0);
        const QString shown = call("get_project", {}).value("content").toArray().first().toObject().value("text").toString();
        QVERIFY(shown.contains(QStringLiteral("\"zoom\"")));
        QVERIFY(!err(call("set_transform", QJsonObject{{"clip_id", id}, {"zoom", "out"}, {"zoom_seconds", 2.0}, {"zoom_smooth", false}})));
        const auto o = c->model().project().clip(clip.id)->transform->zoom;
        QVERIFY(o && o->mode == ZoomMove::Mode::zoomOut && o->p3 == 4 && o->p4 == 6 && !o->smooth);
        QVERIFY(!err(call("set_transform", QJsonObject{{"clip_id", id}, {"zoom", "off"}})));
        QVERIFY(!c->model().project().clip(clip.id)->transform->zoom);
        QCOMPARE(c->model().project().clip(clip.id)->transform->scale, 2.0);
        QVERIFY(err(call("set_transform", QJsonObject{{"clip_id", id}, {"zoom", "sideways"}})));
    }

    void startupLists() {
        // Asked by agents as they start (Codex): answered, empty, without opening Editroom.
        for (const char* m : {"resources/list", "resources/templates/list", "prompts/list"}) {
            QVERIFY(!MCPHandler::opensEditroom(QLatin1String(m)));
            const auto r = MCPHandler::handshake(QJsonObject{{"jsonrpc", "2.0"}, {"id", 1}, {"method", m}});
            QVERIFY(r && r->contains("result"));
        }
        // Only using a tool opens Editroom; anything else (an unknown method, a notification) doesn't (#11).
        QVERIFY(MCPHandler::opensEditroom(QStringLiteral("tools/call")));
        for (const char* m : {"initialize", "ping", "tools/list", "notifications/initialized", "completion/complete", ""})
            QVERIFY(!MCPHandler::opensEditroom(QLatin1String(m)));
    }

    void gradeLevelsAndHDR() {
        // set_grade's levels and enabled (1.0.12); set_sequence's hdr (1.1); get_project lists them.
        c->model().load(Project());
        auto imported = call("import_media", QJsonObject{{"paths", QJsonArray{clip("a_main.mp4")}}});
        const QString video = result(imported).toObject().value("imported").toArray()[0].toObject().value("id").toString();
        const QString id = result(call("add_clip", QJsonObject{{"asset_id", video}, {"duration", 2.0}})).toObject().value("added").toArray()[0].toObject().value("id").toString();
        QVERIFY(!call("set_grade", QJsonObject{{"clip_ids", QJsonArray{id}}, {"shadows_level", 40}, {"highlights_level", -250}}).value("isError").toBool());
        const auto g = c->model().project().clip(*json::parseUuid(id))->grade;
        QVERIFY(g);
        QCOMPARE(g->shadowsLevel, 40.0);
        QCOMPARE(g->highlightsLevel, -100.0);
        QVERIFY(!call("set_grade", QJsonObject{{"clip_ids", QJsonArray{id}}, {"enabled", false}}).value("isError").toBool());
        QVERIFY(c->model().project().clip(*json::parseUuid(id))->grade->off);
        QVERIFY(!GradeBaker::cube(c->model().project().clip(*json::parseUuid(id))->grade));
        auto project = result(call("get_project", {})).toObject();
        QJsonObject gd;
        for (const auto& v : project.value("clips").toArray()) if (v.toObject().value("id").toString() == id) gd = v.toObject().value("grade").toObject();
        QCOMPARE(gd.value("shadows_level").toDouble(), 40.0);
        QCOMPARE(gd.value("enabled").toBool(true), false);
        QVERIFY(!project.value("sequence").toObject().value("hdr").toBool());
        auto seq = result(call("set_sequence", QJsonObject{{"hdr", true}})).toObject();
        QVERIFY(seq.value("hdr").toBool());
        QVERIFY(c->model().project().isHDR());
        QVERIFY(!result(call("set_sequence", QJsonObject{{"hdr", false}})).toObject().value("hdr").toBool());
        QVERIFY(!c->model().project().hdr);
    }
};

QTEST_MAIN(TestMCP)
#include "tst_mcp.moc"
