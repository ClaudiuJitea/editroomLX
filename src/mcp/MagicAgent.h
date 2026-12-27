// MagicAgent.swift and AgentConnect.swift: Magic with Claude (Claude Code), ChatGPT (Codex) or Gemini (the
// Antigravity CLI, `agy`). The agent
// runs with only Editroom's tools (and web search, to find music), pointed at this copy's MCP server with
// a `?draft=` token, so its edits go to a hidden draft; when it finishes they land on the timeline as one
// undo step, and what it said is shown. AgentConnect adds Editroom to Claude Code (`claude mcp add`) and
// to Codex (`~/.codex/config.toml`) for people's own sessions.
#pragma once
#include <QElapsedTimer>
#include <QTimer>
#include <cmath>
#include "MagicMentions.h"
#include "MCPServer.h"
#include "MCPTools.h"
#include <QProcess>
#include <array>
#include <functional>

namespace er {

class MagicAgent : public QObject {
    Q_OBJECT
public:
    enum class Kind { claude, chatgpt, gemini };
    static constexpr std::array<Kind, 3> allKinds{Kind::claude, Kind::chatgpt, Kind::gemini};
    struct ModelOption { QString id, name, blurb; QStringList efforts; QString defaultEffort; };
    MagicAgent(Controller& c, MCPServer& server, QObject* parent = nullptr);

    static QString name(Kind k) { return k == Kind::claude ? QStringLiteral("Claude") : k == Kind::chatgpt ? QStringLiteral("ChatGPT") : QStringLiteral("Gemini"); }
    static QString rawValue(Kind k) { return k == Kind::claude ? QStringLiteral("claude") : k == Kind::chatgpt ? QStringLiteral("chatgpt") : QStringLiteral("gemini"); }
    /// The program Magic runs it with, by name: Claude Code, Codex, or Antigravity's CLI.
    static QString program(Kind k) { return k == Kind::claude ? QStringLiteral("Claude Code") : k == Kind::chatgpt ? QStringLiteral("Codex") : QStringLiteral("Antigravity"); }
    /// The CLI on $PATH, ~/.local/bin or ~/.npm-global/bin (nullopt: not installed).
    static QString cli(Kind k);
    std::vector<ModelOption> models(Kind k) const;
    QString model(Kind k) const;
    QString effort(Kind k) const;
    void setModel(Kind k, const QString& id, const QString& effort);
    /// The AIs the Magic panel offers (Settings › Magic, In Magic), by raw name in their usual order ("claude",
    /// "chatgpt", "gemini", "local"), at least one. Until they're chosen, the AIs on this computer and Local.
    static QStringList shownTabs();
    static void setShownTabs(const QStringList& tabs);
    static std::optional<Kind> kind(const QString& raw);

    static QString brief(const QString& request, const Project& p, const std::optional<MagicPointers>& pointers = std::nullopt);
    /// Where they were pointing when they asked, and what each @ in the request means (MagicAgent.pointing).
    static std::optional<QString> pointing(const MagicPointers& ptr, const QString& request, const Project& p);
    void start(const QString& request, Kind k);
    void stop();
    bool running() const { return process_ != nullptr || helper_ != nullptr; }
    /// The program's sign-in has run out or been turned down: "401", "OAuth access token has expired",
    /// "Please run /login", "Not logged in"…
    static bool signInExpired(const QString& text);
    /// The tab in front (Magic works on it; switching tabs waits while it does).
    void setController(Controller& c) { if (!running()) c_ = &c; }
    QString status() const { return status_; }
    const QString& activity() const { return activity_; }
    /// The AI working now (or last).
    Kind kind() const { return kind_; }
    /// "Opus 5.6 · Low": the model and how hard it thinks (MagicAgent.modelLabel).
    QString modelLabel(Kind k) const;
    static QString effortName(const QString& e);
    /// The last run's model and how long it took, for the note: "Opus 5.6 · Low · 54s".
    QString detail() const { return QStringLiteral("%1 · %2s").arg(runDetail_).arg(int(std::round(lastSeconds_))); }
    /// Editroom's connection is open to AI apps and this one has Editroom added (MagicAgent.connected).
    bool connected(Kind k) const;
    /// Connecting it from the Magic panel: AI apps are let in, and Editroom is added to the app's settings.
    bool connectApp(Kind k, QString* error = nullptr);
    /// What's being typed in the Magic box, kept while it's closed and cleared when it's sent.
    QString prompt;

signals:
    void statusChanged(const QString& status);
    /// The run ended: what the agent said, and whether the timeline changed.
    void finished(const QString& said, bool changed, const QString& failure);

private:
    void read(const QByteArray& line);
    void readAntigravity(const QJsonObject& j);
    void done(int code);
    /// Checks the program is signed in, then runs (MagicAgent.signIn): asks to sign in when it isn't.
    void launch(const QString& request, Kind k);
    /// Runs a program to the end (stoppable, through stop()) and hands back what it printed.
    void runHelper(const QString& exe, const QStringList& args, std::function<void(const QString&)> then);
    static bool signedInFrom(Kind k, const QString& out);
    static QStringList signedInArgs(Kind k);
    /// Signs in, in the browser (Claude Code, Codex), then asks again; or, for Gemini, says to sign in to Antigravity.
    void signIn(const QString& request, Kind k, bool again);
    void askToSignInToAntigravity();
    static QString doing(const QString& tool);
    /// What the latest tool call is doing ("looking at karaoke", "placing boat_wide"), said in place of the stage while
    /// it's fresh; a moment after the call is done, back to the stage unless another has started.
    QString activity_;
    QTimer activityOver_;
    Controller* c_;
    MCPServer& server_;
    QProcess* process_ = nullptr;
    QProcess* helper_ = nullptr;
    Kind kind_ = Kind::claude;
    MCPDraft* draft_ = nullptr;
    QByteArray pending_, errors_;
    QString lastMessage_, failure_, status_, request_;
    bool stopped_ = false;
    QElapsedTimer started_;
    QString runDetail_;
    double lastSeconds_ = 0;
};

namespace AgentConnect {
/// `claude mcp add --scope user --transport http editroom <endpoint>`.
bool connectClaudeCode(QString* error = nullptr);
bool disconnectClaudeCode(QString* error = nullptr);
bool claudeCodeConnected();
/// An `[mcp_servers.editroom]` section in ~/.codex/config.toml (a copy of the old file kept once).
bool connectCodex(QString* error = nullptr);
bool disconnectCodex(QString* error = nullptr);
bool codexConnected();
QString removingEditroom(const QString& toml);
QString tomlString(const QString& s);
/// Antigravity: an `editroom` entry in ~/.gemini/config/mcp_config.json's mcpServers (everything else kept).
bool connectAntigravity(QString* error = nullptr);
bool disconnectAntigravity(QString* error = nullptr);
bool antigravityConnected();
QString antigravityConfig();
} // namespace AgentConnect

} // namespace er
