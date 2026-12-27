// MCPServer.swift: MCP's Streamable HTTP transport with plain JSON replies, on this computer only
// (127.0.0.1:47920, or any free port when another copy has it). Local callers by name only and no web
// pages. `MCPHandler::handshake` also answers for the `--mcp` bridge while Editroom is closed.
// The connections are read and answered on a thread of their own, so a busy window can't leave an agent
// hanging: its hello is answered within 3 seconds and a tool it uses within 15, saying the app is busy.
#pragma once
#include "ui/Controller.h"
#include <QDateTime>
#include <QPointer>
#include <QJsonObject>
#include <QTcpServer>
#include <atomic>
#include <memory>

class QThread;

namespace er {

namespace MCPHandler {
/// initialize, ping and tools/list: needing nothing from the editor.
std::optional<QJsonObject> handshake(const QJsonObject& req);
/// Whether a request needs Editroom itself, and opens it when it's closed: only using a tool does. Everything
/// else an agent sends (its hello, pings, asking what there is, as it starts up or now and then) is answered
/// without it, so an AI app starting or idling never opens Editroom.
bool opensEditroom(const QString& method);
QJsonObject error(const QJsonValue& id, int code, const QString& message);
}

/// Which project an agent is working in: a tab, and the project it held then.
class MCPPlace {
public:
    explicit MCPPlace(Controller& c);
    bool isFront(const Controller& front) const;
    QString refusal(const QString& tool, const QString& front) const;
    /// The tab, if it's still open.
    Controller* controller() const { return c_; }
    const QString& title() const { return title_; }
    /// Tools that choose the project to work in, by opening one or by looking at the one in front.
    static bool settles(const QString& tool);
    static bool opens(const QString& tool);
    /// Tools that do no harm whichever project is in front.
    static bool anywhere(const QString& tool);

private:
    QPointer<Controller> c_;
    int loaded_;
    QString title_, path_;
};

class MCPNet;

class MCPServer : public QObject {
    Q_OBJECT
public:
    static constexpr quint16 port = 47920;
    struct Client { QString id, name; QDateTime lastSeen; };
    explicit MCPServer(Controller& c, QObject* parent = nullptr);
    ~MCPServer() override;
    /// How long the window has to take a request before it's answered without it: a hello, or a tool.
    static constexpr int handshakeWaitMs = 3000, toolWaitMs = 15000;
    /// The answer to a request the window didn't take in time (MCPServer.answerBusy).
    static QJsonObject busyReply(const QJsonObject& req, int toolWaitSeconds = toolWaitMs / 1000);
    /// Only the tab in front talks to the AI apps.
    void setController(Controller& c) { c_ = &c; }
    bool start();
    void stop();
    bool running() const { return listening_; }
    quint16 listeningPort() const { return port_; }
    QString problem() const { return problem_; }
    const std::map<QString, Client>& clients() const { return clients_; }
    static QString displayName(const QString& raw);
    /// An agent said hello, by its session.
    void meet(const QString& session, const QString& client);
    /// One JSON-RPC request (for tests and the HTTP path).
    QJsonObject handle(const QJsonObject& req, const QString& session, const QString& draftToken = {});
    /// "AI Agents" (other apps may connect); off leaves only this copy's own Magic runs.
    void setEnabled(bool on) { enabled_ = on; enabledNow_ = on; }
    bool enabled() const { return enabled_; }
    QString endpoint() const { return QStringLiteral("http://127.0.0.1:%1/mcp").arg(listeningPort()); }

signals:
    void clientsChanged();
    /// `doing`: what the call is about to do ("looking at karaoke"), if there's a way to say it.
    void toolCalled(const QString& tool, const QString& draftToken, const QString& doing);
    void toolFinished(const QString& draftToken);

private:
    friend class MCPNet;
    /// In the window: the checks that need it, keeping track of agents, and running the request. With `answer`
    /// false the request was already answered as busy, so it's only noted, not run.
    void respond(quint64 conn, const QJsonObject& req, QString session, const QString& draftToken, bool answer);
    Controller* c_;
    MCPNet* net_;
    QThread* thread_;
    bool listening_ = false;
    quint16 port_ = 0;
    std::atomic<bool> enabledNow_{true};
    QString problem_;
    std::map<QString, Client> clients_;
    /// The project each agent is working in, by session: tools work on the tab in front, which the person can change.
    std::map<QString, MCPPlace> places_;
    bool enabled_ = true;
};

/// `editroom-lx --mcp`: stdin/stdout lines to and from the running app's server. While Editroom is closed,
/// everything but using a tool is answered here, so an agent starting up or idling doesn't open Editroom; the
/// first tool it uses opens it.
int runMCPBridge(int argc, char** argv);

} // namespace er
