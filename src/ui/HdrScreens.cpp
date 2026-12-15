#include "HdrScreens.h"
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>
#ifdef ER_HAVE_DBUS
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusMetaType>
#endif

namespace er {

namespace {
#ifdef ER_HAVE_DBUS
const QString mutter = QStringLiteral("org.gnome.Mutter.DisplayConfig");
const QString mutterPath = QStringLiteral("/org/gnome/Mutter/DisplayConfig");

/// GNOME: GetCurrentState's monitors, a((ssss)a(siiddada{sv})a{sv}): each monitor's connector and its colour mode.
QHash<QString, bool> askGnome(bool* answered) {
    QHash<QString, bool> out;
    *answered = false;
    QDBusMessage call = QDBusMessage::createMethodCall(mutter, mutterPath, mutter, QStringLiteral("GetCurrentState"));
    const QDBusMessage reply = QDBusConnection::sessionBus().call(call, QDBus::Block, 1500);
    if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().size() < 2) return out;
    const QDBusArgument monitors = reply.arguments().at(1).value<QDBusArgument>();
    monitors.beginArray();
    while (!monitors.atEnd()) {
        monitors.beginStructure();
        QString connector, vendor, product, serial;
        monitors.beginStructure();
        monitors >> connector >> vendor >> product >> serial;
        monitors.endStructure();
        monitors.beginArray();
        while (!monitors.atEnd()) {
            monitors.beginStructure();
            QString id;
            int w = 0, h = 0;
            double rate = 0, scale = 0;
            monitors >> id >> w >> h >> rate >> scale;
            monitors.beginArray();
            while (!monitors.atEnd()) { double s = 0; monitors >> s; }
            monitors.endArray();
            QVariantMap props;
            monitors >> props;
            monitors.endStructure();
        }
        monitors.endArray();
        QVariantMap props;
        monitors >> props;
        monitors.endStructure();
        // 0 is the default (SDR); the others are HDR modes (BT.2100).
        out[connector] = props.value(QStringLiteral("color-mode")).toUInt() != 0;
    }
    monitors.endArray();
    *answered = true;
    return out;
}
#endif

/// KDE Plasma: kscreen-doctor's outputs, by name, with whether HDR is on.
QHash<QString, bool> askKde(bool* answered) {
    QHash<QString, bool> out;
    *answered = false;
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("kscreen-doctor"));
    if (tool.isEmpty()) return out;
    QProcess p;
    p.start(tool, {QStringLiteral("-j")});
    if (!p.waitForFinished(2000) || p.exitCode() != 0) { p.kill(); return out; }
    const QJsonArray outputs = QJsonDocument::fromJson(p.readAllStandardOutput()).object().value(QStringLiteral("outputs")).toArray();
    for (const auto& o : outputs) {
        const QJsonObject output = o.toObject();
        if (!output.value(QStringLiteral("enabled")).toBool(true)) continue;
        out[output.value(QStringLiteral("name")).toString()] = output.value(QStringLiteral("hdr")).toBool();
    }
    *answered = !outputs.isEmpty();
    return out;
}
} // namespace

HdrScreens& HdrScreens::instance() {
    static HdrScreens* one = new HdrScreens;
    return *one;
}

HdrScreens::HdrScreens() {
    const QString force = qEnvironmentVariable("EDITROOM_HDR_VIEWER");
    if (force == QLatin1String("1")) forced_ = 1;
    else if (force == QLatin1String("0")) forced_ = 0;
#ifdef ER_HAVE_DBUS
    QDBusConnection::sessionBus().connect(mutter, mutterPath, mutter, QStringLiteral("MonitorsChanged"), this, SLOT(monitorsChanged()));
#endif
    refresh();
}

void HdrScreens::monitorsChanged() {
    refresh();
}

void HdrScreens::refresh() {
    if (forced_ >= 0) return;
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").toLower();
    QHash<QString, bool> found;
    bool answered = false;
#ifdef ER_HAVE_DBUS
    if (desktop.contains(QLatin1String("gnome"))) found = askGnome(&answered);
#endif
    if (!answered && desktop.contains(QLatin1String("kde"))) found = askKde(&answered);
    if (found == screens_) return;
    screens_ = found;
    emit changed();
}

void HdrScreens::setForTest(const QHash<QString, bool>& screens) {
    forced_ = -1;
    screens_ = screens;
    emit changed();
}

bool HdrScreens::on(const QScreen* screen) const {
    if (forced_ >= 0) return forced_ == 1;
    if (screen) if (auto it = screens_.find(screen->name()); it != screens_.end()) return *it;
    for (bool hdr : screens_) if (hdr) return true;
    return false;
}

} // namespace er
