// Settings, colours and the application style.
#pragma once
#include <QColor>
#include <QObject>
#include <functional>
#include <QProxyStyle>
#include <QString>
#include <QVariantList>

struct Settings {
    QString theme = "dark";     // dark system light nord dracula solarized
    QString accent = "#d28616";
    int brightness = 100;     // 50..160
    int scale = 100;          // percent, applied at start
    int transparency = 0;     // 0..90
    bool blur = false;
    bool showProcessDiskIO = false;
    bool showProcessGPU = true;
    QList<int> logSplit{560, 420};
    bool keepMonitoring = false;     // keep sampling while minimized
    int interval = 2;                // seconds between refreshes
    int width = 1200, height = 800, tab = 0;

    static QString dir();
    static Settings load();
    bool save() const;            // preferences; false: see saveError()
    void saveState() const;       // window size, open tab, splitter: never touches the preferences
    static QString file();
    QByteArray toJson() const;
    static QString saveError();
};

namespace theme {
struct Colors { QColor window, raised, text, muted, line, accent; };
QList<QPair<QString, QString>> list();                 // id, name
Colors colors(const QString &id);                      // before brightness and custom accent
Colors kdeColors(const QString &kdeglobals);           // invalid window colour if there is no scheme
bool isDark();

// Calls `changed` when the desktop's colour settings change.
class SystemWatcher : public QObject {
    Q_OBJECT
public:
    SystemWatcher(QObject *parent, std::function<void()> changed);
private slots:
    void portalChanged(const QString &space);
private:
    std::function<void()> changed_;
};
void apply(const Settings &s);          // palette + stylesheet, takes effect at once
QColor accent();
QColor background();                    // opaque window colour at the current brightness
QColor text();
QColor muted();
QColor line();

// Gives menus, combo popups and tooltips see-through corners so they can be rounded.
class Style : public QProxyStyle {
public:
    Style();
    void polish(QWidget *w) override;
    using QProxyStyle::polish;
};
}
