#include "MCPServer.h"
#include <QJsonArray>
#include "MCPTools.h"
#include "model/Json.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QProcess>
#include <QTcpSocket>
#include <QThread>
#include <QTimer>
#include <QPointer>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <cstdio>
#include <iostream>

namespace er {

static const QStringList kVersions = {"2025-06-18", "2025-03-26", "2024-11-05"};

QJsonObject MCPHandler::error(const QJsonValue& id, int code, const QString& message) {
    return QJsonObject{{"jsonrpc", "2.0"}, {"id", id.isUndefined() ? QJsonValue() : id}, {"error", QJsonObject{{"code", code}, {"message", message}}}};
}

std::optional<QJsonObject> MCPHandler::handshake(const QJsonObject& req) {
    const QJsonValue id = req.value("id");
    const QJsonObject params = req.value("params").toObject();
    auto ok = [&](const QJsonObject& result) { return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}; };
    const QString method = req.value("method").toString();
    if (method == QLatin1String("initialize")) {
        const QString asked = params.value("protocolVersion").toString(kVersions[0]);
        return ok(QJsonObject{{"protocolVersion", kVersions.contains(asked) ? asked : kVersions[0]},
                              {"capabilities", QJsonObject{{"tools", QJsonObject{{"listChanged", false}}}}},
                              {"serverInfo", QJsonObject{{"name", "editroom"}, {"title", "EditroomLX"}, {"version", "1.0"}}},
                              {"instructions", MCPTools::instructions()}});
    }
    if (method == QLatin1String("ping")) return ok(QJsonObject{});
    if (method == QLatin1String("tools/list")) return ok(QJsonObject{{"tools", MCPTools::definitions()}});
    // Asked by some agents as they start (Codex): Editroom has neither, and saying so mustn't open it.
    if (method == QLatin1String("resources/list")) return ok(QJsonObject{{"resources", QJsonArray{}}});
    if (method == QLatin1String("resources/templates/list")) return ok(QJsonObject{{"resourceTemplates", QJsonArray{}}});
    if (method == QLatin1String("prompts/list")) return ok(QJsonObject{{"prompts", QJsonArray{}}});
    return std::nullopt;
}

bool MCPHandler::opensEditroom(const QString& method) { return method == QLatin1String("tools/call"); }

/// The connections, on their own thread: reading requests, the checks that need nothing from the window, and
/// sending every answer.
class MCPNet : public QObject {
public:
    explicit MCPNet(MCPServer* owner) : owner_(owner), server_(new QTcpServer(this)) {
        connect(server_, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = server_->nextPendingConnection()) serve(s);
        });
    }
    QTcpServer* server() const { return server_; }
    void send(quint64 id, const QByteArray& status, const QByteArray& b = {}, const std::map<QByteArray, QByteArray>& headers = {}) {
        auto it = conns_.find(id);
        if (it == conns_.end()) return;
        QTcpSocket* s = it->second;
        conns_.erase(it);
        if (!s) return;
        QByteArray head = "HTTP/1.1 " + status + "\r\nContent-Length: " + QByteArray::number(b.size()) + "\r\nConnection: close\r\n";
        for (const auto& [k, v] : headers) head += k + ": " + v + "\r\n";
        s->write(head + "\r\n" + b);
        s->flush();
        s->disconnectFromHost();
    }
    void sendJSON(quint64 id, const QJsonObject& reply, const QString& session) {
        std::map<QByteArray, QByteArray> headers{{"Content-Type", "application/json"}};
        if (!session.isEmpty()) headers["Mcp-Session-Id"] = session.toLatin1();
        send(id, "200 OK", json::write(reply, false), headers);
    }
    void closeAll() {
        server_->close();
        for (auto& [id, s] : conns_) if (s) s->abort();
        conns_.clear();
    }

private:
    void serve(QTcpSocket* s) {
        const quint64 id = next_++;
        conns_[id] = s;
        auto buf = std::make_shared<QByteArray>();
        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        connect(s, &QObject::destroyed, this, [this, id] { conns_.erase(id); });
        connect(s, &QTcpSocket::readyRead, this, [this, s, id, buf] {
            buf->append(s->readAll());
            const qsizetype end = buf->indexOf("\r\n\r\n");
            if (end < 0) { if (buf->size() > (32 << 20)) s->close(); return; }
            const QList<QByteArray> lines = buf->left(end).split('\n');
            const QList<QByteArray> first = lines.value(0).trimmed().split(' ');
            if (first.size() < 2) { s->close(); return; }
            std::map<QByteArray, QByteArray> h;
            for (qsizetype i = 1; i < lines.size(); ++i) {
                const qsizetype c = lines[i].indexOf(':');
                if (c > 0) h[lines[i].left(c).trimmed().toLower()] = lines[i].mid(c + 1).trimmed();
            }
            const qsizetype length = h.count("content-length") ? h["content-length"].toLongLong() : 0;
            if (buf->size() - (end + 4) < length) return; // the body is still coming
            const QByteArray method = first[0], path = first[1], body = buf->mid(end + 4, length);
            buf->clear();
            route(id, method, path, body, h);
        });
    }

    void route(quint64 id, const QByteArray& method, const QByteArray& path, const QByteArray& body, std::map<QByteArray, QByteArray>& h) {
        // Only local callers by name, and no web pages: a page in a browser can't reach in.
        const QByteArray hostName = h["host"].split(':').value(0);
        if (hostName != "127.0.0.1" && hostName != "localhost" && hostName != "[::1]") return send(id, "403 Forbidden");
        if (h.count("origin") && !h["origin"].isEmpty()) {
            const QString host = QUrl(QString::fromLatin1(h["origin"])).host();
            if (host != QLatin1String("127.0.0.1") && host != QLatin1String("localhost")) return send(id, "403 Forbidden");
        }
        if (!path.startsWith("/mcp")) return send(id, "404 Not Found");
        // A Magic run's agent works on a hidden draft, named in its address.
        const QString draftToken = QUrlQuery(QUrl(QString::fromLatin1(path)).query()).queryItemValue(QStringLiteral("draft"));
        // With AI Agents off, the connection is only open for this copy's own Magic runs (checked again in the window).
        if (!owner_->enabledNow_ && draftToken.isEmpty()) return send(id, "403 Forbidden");
        if (method == "DELETE") {
            const QString session = QString::fromLatin1(h["mcp-session-id"]);
            MCPServer* owner = owner_;
            QMetaObject::invokeMethod(owner, [owner, session] { owner->clients_.erase(session); owner->places_.erase(session); emit owner->clientsChanged(); }, Qt::QueuedConnection);
            return send(id, "200 OK");
        }
        if (method != "POST") return send(id, "405 Method Not Allowed", {}, {{"Allow", "POST, DELETE"}});
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(body, &pe);
        if (pe.error != QJsonParseError::NoError || !doc.isObject())
            return send(id, "400 Bad Request", json::write(MCPHandler::error(QJsonValue(), -32700, QStringLiteral("Parse error")), false), {{"Content-Type", "application/json"}});
        const QJsonObject req = doc.object();
        const QString rpc = req.value("method").toString();
        const QString session = rpc == QLatin1String("initialize") ? QUuid::createUuid().toString(QUuid::WithoutBraces).toUpper()
                                                                  : QString::fromLatin1(h["mcp-session-id"]);
        // Whichever comes first: the window taking it, or the wait running out (then it's answered here).
        auto turn = std::make_shared<std::atomic<int>>(0);
        MCPServer* owner = owner_;
        QMetaObject::invokeMethod(owner, [owner, id, req, session, draftToken, turn] {
            int pending = 0;
            owner->respond(id, req, session, draftToken, turn->compare_exchange_strong(pending, 1));
        }, Qt::QueuedConnection);
        QTimer::singleShot(rpc == QLatin1String("tools/call") ? MCPServer::toolWaitMs : MCPServer::handshakeWaitMs, this, [this, id, req, session, turn] {
            int pending = 0;
            if (!turn->compare_exchange_strong(pending, 2)) return;
            if (!req.contains("id")) return send(id, "202 Accepted");
            std::fprintf(stderr, "EditroomLX MCP: the window didn't take %s in time; answered without it\n", qPrintable(req.value("method").toString()));
            sendJSON(id, MCPServer::busyReply(req), session);
        });
    }

    MCPServer* owner_;
    QTcpServer* server_;
    std::map<quint64, QPointer<QTcpSocket>> conns_;
    quint64 next_ = 1;
};

QJsonObject MCPServer::busyReply(const QJsonObject& req, int toolWaitSeconds) {
    const QJsonValue id = req.value("id");
    if (req.value("method").toString() == QLatin1String("tools/call")) {
        const QString name = req.value("params").toObject().value("name").toString(QStringLiteral("the tool"));
        const QString text = QStringLiteral("EditroomLX is busy: its window hasn't responded for %1 seconds, so %2 wasn't run and nothing changed. "
                                            "Wait a little and try again. If it stays busy, ask the person to check EditroomLX.").arg(toolWaitSeconds).arg(name);
        return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", MCPTools::failure(text)}};
    }
    if (auto r = MCPHandler::handshake(req)) return *r;
    return MCPHandler::error(id, -32000, QStringLiteral("EditroomLX is busy: its window isn't responding. Try again in a moment."));
}

MCPServer::MCPServer(Controller& c, QObject* parent) : QObject(parent), c_(&c), net_(new MCPNet(this)), thread_(new QThread(this)) {
    // What the hello and the tool list say, read now: the connections' thread answers with them when the window is busy.
    (void)MCPTools::instructions();
    (void)MCPTools::definitions();
    thread_->setObjectName(QStringLiteral("EditroomLX MCP"));
    net_->moveToThread(thread_);
    thread_->start();
}

MCPServer::~MCPServer() {
    QMetaObject::invokeMethod(net_, [this] { net_->closeAll(); }, Qt::BlockingQueuedConnection);
    thread_->quit();
    thread_->wait();
    delete net_;
}

bool MCPServer::start() {
    if (listening_) return true;
    bool ok = false, other = false;
    QString why;
    QMetaObject::invokeMethod(net_, [&] {
        QTcpServer* sv = net_->server();
        // This computer only: never reachable from the network.
        if (sv->listen(QHostAddress::LocalHost, port)) ok = true;
        else {
            why = sv->errorString();
            if (sv->listen(QHostAddress::LocalHost, 0)) { ok = true; other = true; }
        }
        port_ = sv->serverPort();
    }, Qt::BlockingQueuedConnection);
    listening_ = ok;
    if (ok && !other) problem_.clear();
    else if (ok) problem_ = QStringLiteral("Another copy of EditroomLX is answering AI apps; this one only runs its own Magic.");
    else problem_ = QStringLiteral("Couldn't listen on port %1: %2").arg(port).arg(why);
    return ok;
}

void MCPServer::stop() {
    QMetaObject::invokeMethod(net_, [this] { net_->server()->close(); }, Qt::BlockingQueuedConnection);
    listening_ = false;
}


QString MCPServer::displayName(const QString& raw) {
    const QString s = raw.toLower();
    if (s.contains(QLatin1String("claude"))) return QStringLiteral("Claude");
    if (s.contains(QLatin1String("codex"))) return QStringLiteral("Codex");
    if (s.contains(QLatin1String("chatgpt")) || s.contains(QLatin1String("openai"))) return QStringLiteral("ChatGPT");
    QString w = raw;
    w.replace(u'-', u' ').replace(u'_', u' ');
    return w.left(1).toUpper() + w.mid(1);
}

void MCPServer::meet(const QString& session, const QString& client) {
    clients_[session] = Client{session, displayName(client), QDateTime::currentDateTime()};
    emit clientsChanged();
}

// MARK: Places

MCPPlace::MCPPlace(Controller& c) : c_(&c), loaded_(c.model().projectsLoaded()), title_(c.model().title()), path_(c.model().openPath()) {}

bool MCPPlace::opens(const QString& tool) { return tool == QLatin1String("new_project") || tool == QLatin1String("open_project"); }
bool MCPPlace::settles(const QString& tool) { return tool == QLatin1String("get_project") || opens(tool); }
bool MCPPlace::anywhere(const QString& tool) { return settles(tool) || tool == QLatin1String("list_looks"); }
bool MCPPlace::isFront(const Controller& front) const { return c_ == &front && const_cast<Controller&>(front).model().projectsLoaded() == loaded_; }

QString MCPPlace::refusal(const QString& tool, const QString& front) const {
    const QString path = c_ && !c_->model().openPath().isEmpty() ? c_->model().openPath() : path_;
    const QString back = path.isEmpty() ? QStringLiteral("to go back to “%1”, which isn't saved, the person has to pick its tab").arg(title_)
                                        : QStringLiteral("open_project with %1 goes back to “%2”").arg(path, title_);
    return QStringLiteral("“%1” is in front in EditroomLX now, not “%2”, the project you were working in, so %3 wasn't run and nothing changed. "
                          "Ask the person before switching projects, since they may be using this one. Then: %4, or get_project to work on “%1” instead.")
        .arg(front, title_, tool, back);
}

QJsonObject MCPServer::handle(const QJsonObject& req, const QString& session, const QString& draftToken) {
    if (auto r = MCPHandler::handshake(req)) return *r;
    const QJsonValue id = req.value("id");
    const QJsonObject params = req.value("params").toObject();
    if (req.value("method").toString() != QLatin1String("tools/call")) return MCPHandler::error(id, -32601, QStringLiteral("Method not found"));
    const QString name = params.value("name").toString();
    const QString who = clients_.count(session) ? clients_[session].name : QStringLiteral("Agent");
    MCPDraft* draft = nullptr;
    if (!draftToken.isEmpty()) {
        draft = MCPDraft::find(draftToken);
        if (!draft) return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", MCPTools::failure(QStringLiteral("This Magic edit was stopped or has finished. Stop now."))}};
    }
    const auto answer = [&id](const QJsonObject& result) { return QJsonObject{{"jsonrpc", "2.0"}, {"id", id}, {"result", result}}; };
    // The person has changed tabs since this agent's last call: its edits don't go to the wrong project.
    Controller* target = c_;
    std::optional<MCPPlace> place;
    const bool known = !draft && clients_.count(session);
    if (known) if (auto it = places_.find(session); it != places_.end()) place = it->second;
    const bool moved = place && !place->isFront(*target);
    if (moved) {
        // How its own export is going, wherever the person is now.
        if (name == QLatin1String("export_status") && place->controller()) target = place->controller();
        else if (!MCPPlace::anywhere(name)) return answer(MCPTools::failure(place->refusal(name, target->model().title())));
    }
    const QJsonObject args = params.value("arguments").toObject();
    emit toolCalled(name, draftToken, MCPTools::describe(name, args, draft ? draft->project : target->model().project()));
    QJsonObject result;
    QPointer<Controller> still = target;
    const Controller::Use use(*target);
    try {
        QJsonArray content = MCPTools::call(name, args, *target, who, draft);
        // (It may have disconnected while this ran.)
        if (known && clients_.count(session) && (!moved || MCPPlace::settles(name))) {
            // new_project and open_project have put another tab in front; anything else worked on `target`.
            if (Controller* now = MCPPlace::opens(name) ? c_ : still.data()) places_.insert_or_assign(session, MCPPlace(*now));
        }
        if (moved && name == QLatin1String("get_project"))
            content.append(QJsonObject{{"type", "text"}, {"text", QStringLiteral("Note: this isn't the project you were working in (“%1”). “%2” is in front now. Unless the person has said to work on this one, check with them before changing it.").arg(place->title(), still ? still->model().title() : QString())}});
        result = QJsonObject{{"content", content}, {"isError", false}};
    } catch (const MCPToolError& e) {
        result = MCPTools::failure(e.message);
    }
    emit toolFinished(draftToken);
    return answer(result);
}

void MCPServer::respond(quint64 conn, const QJsonObject& req, QString session, const QString& draftToken, bool answer) {
    auto send = [this, conn, answer](const QByteArray& status) {
        if (answer) QMetaObject::invokeMethod(net_, [this, conn, status] { net_->send(conn, status); }, Qt::QueuedConnection);
    };
    // With AI Agents off, the connection is only open for this copy's own Magic runs.
    if (!enabled_ && !MCPDraft::find(draftToken)) return send("403 Forbidden");
    if (req.value("method").toString() == QLatin1String("initialize")) {
        const QString client = req.value("params").toObject().value("clientInfo").toObject().value("name").toString(QStringLiteral("Agent"));
        // Magic's own agent isn't listed as a connected app.
        if (draftToken.isEmpty()) meet(session, client);
    } else if (!session.isEmpty() && draftToken.isEmpty()) {
        if (!clients_.count(session)) clients_[session] = Client{session, QStringLiteral("Agent"), {}};
        clients_[session].lastSeen = QDateTime::currentDateTime();
    }
    // Notifications get no reply.
    if (!req.contains("id")) return send("202 Accepted");
    // Already answered as busy: nothing is run.
    if (!answer) return;
    const QJsonObject reply = handle(req, session, draftToken);
    QMetaObject::invokeMethod(net_, [this, conn, reply, session] { net_->sendJSON(conn, reply, session); }, Qt::QueuedConnection);
}

// MARK: Bridge

namespace {
/// One POST to the app's server; status 0 when it isn't there.
std::pair<int, QByteArray> post(const QByteArray& body, QString& session, const QByteArray& from) {
    QTcpSocket s;
    s.connectToHost(QHostAddress::LocalHost, MCPServer::port);
    if (!s.waitForConnected(1000)) return {0, {}};
    QByteArray req = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:" + QByteArray::number(MCPServer::port) +
                     "\r\nContent-Type: application/json\r\nAccept: application/json, text/event-stream\r\nContent-Length: " +
                     QByteArray::number(body.size()) + "\r\n";
    if (!session.isEmpty()) req += "Mcp-Session-Id: " + session.toLatin1() + "\r\n";
    if (!from.isEmpty()) req += "X-Editroom-From: " + from + "\r\n";
    s.write(req + "\r\n" + body);
    QByteArray resp;
    while (s.waitForReadyRead(600000)) resp += s.readAll();
    resp += s.readAll();
    const qsizetype end = resp.indexOf("\r\n\r\n");
    if (end < 0) return {0, {}};
    const QList<QByteArray> lines = resp.left(end).split('\n');
    const int status = lines.value(0).split(' ').value(1).toInt();
    for (const auto& l : lines) if (l.toLower().startsWith("mcp-session-id:")) session = QString::fromLatin1(l.mid(15).trimmed());
    return {status, resp.mid(end + 4)};
}
void writeLine(const QByteArray& reply) {
    QByteArray out = reply;
    out.replace('\n', ' ');
    std::fwrite(out.constData(), 1, size_t(out.size()), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}
} // namespace

int runMCPBridge(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    const QByteArray from = args.indexOf(QStringLiteral("--from")) >= 0 ? args.value(args.indexOf(QStringLiteral("--from")) + 1).toUtf8() : QByteArray();
    QString session;
    bool launched = false;
    QByteArray heldHello;
    auto launch = [&] {
        if (launched) return;
        launched = true;
        QProcess::startDetached(QCoreApplication::applicationFilePath(), {});
    };
    std::string line;
    while (std::getline(std::cin, line)) {
        const QByteArray data = QByteArray::fromStdString(line).trimmed();
        if (data.isEmpty()) continue;
        const QJsonObject json = QJsonDocument::fromJson(data).object();
        const QString method = json.value("method").toString();
        const bool hasId = json.contains("id");
        // Anything but using a tool: Editroom's own answer if it's open; with it closed, answered here (what it would
        // say, or that it doesn't do that), and Editroom isn't opened.
        if (!MCPHandler::opensEditroom(method)) {
            auto [status, body] = post(data, session, from);
            QByteArray reply;
            if (status == 200) reply = body;
            else if (status == 0) {
                if (method == QLatin1String("initialize")) heldHello = data;
                // A reply to something asked of the agent (no method) or a notification needs no answer.
                if (!method.isEmpty() && hasId) {
                    const QJsonObject answer = MCPHandler::handshake(json).value_or(
                        MCPHandler::error(json.value("id"), -32601, QStringLiteral("Method not found: %1").arg(method)));
                    reply = json::write(answer, false);
                }
            } else if (status != 202) reply = body;
            if (!reply.isEmpty() && hasId) writeLine(reply);
            continue;
        }
        QByteArray reply;
        bool answered = false;
        // Up to about 20 seconds for the app to start and begin listening.
        for (int attempt = 0; attempt < 80; ++attempt) {
            if (!heldHello.isEmpty()) {
                if (post(heldHello, session, from).first == 0) { launch(); QThread::msleep(250); continue; }
                heldHello.clear();
            }
            auto [status, body] = post(data, session, from);
            if (status == 200 || status == 202) { reply = status == 200 ? body : QByteArray(); answered = true; launched = false; break; }
            if (status == 0) { launch(); QThread::msleep(250); continue; }
            reply = body;
            answered = true;
            break;
        }
        if (!answered && hasId)
            reply = json::write(MCPHandler::error(json.value("id"), -32000,
                QStringLiteral("EditroomLX isn't answering. Open EditroomLX and turn on AI Agents (Edit menu > Settings… > Magic).")), false);
        if (!reply.isEmpty() && hasId) writeLine(reply);
    }
    return 0;
}

} // namespace er
