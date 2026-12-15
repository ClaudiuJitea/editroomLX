// Which screens are in HDR mode now, for the viewer (the Mac's EDR: macOS says how much headroom a screen has; on
// Linux the desktop has an HDR switch per screen). GNOME (48 and later) says over D-Bus: a monitor's "color-mode"
// is 0 for SDR. KDE Plasma 6: `kscreen-doctor -j`, an output's "hdr". EDITROOM_HDR_VIEWER=1 or 0 overrides both.
// Other desktops: SDR. Asked again when GNOME's monitors change, and on refresh().
#pragma once
#include <QHash>
#include <QObject>
#include <QString>

class QScreen;

namespace er {

class HdrScreens : public QObject {
    Q_OBJECT
public:
    static HdrScreens& instance();
    /// Whether this screen shows HDR now. A screen the desktop didn't name (or none) counts if any screen is HDR.
    bool on(const QScreen* screen) const;
    /// Asks the desktop again.
    void refresh();
    /// For tests and for desktops this doesn't know: what the desktop said, by connector ("eDP-1": on).
    void setForTest(const QHash<QString, bool>& screens);
signals:
    void changed();
private slots:
    void monitorsChanged();
private:
    HdrScreens();
    QHash<QString, bool> screens_;
    int forced_ = -1;
};

} // namespace er
