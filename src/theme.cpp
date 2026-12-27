#include "theme.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusArgument>
#include <QDBusVariant>
#include <QFileSystemWatcher>
#include <QStyleHints>
#include <QTimer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QWidget>

QString Settings::dir() {
    const QString base = qEnvironmentVariable("XDG_CONFIG_HOME");
    return (base.isEmpty() ? QDir::homePath() + "/.config" : base) + "/elve-monitor";
}

// Preferences and window state live in separate files, so a copy of the app that only moves
// between tabs can never write old preferences over newer ones. Versions up to 2.0 wrote
// settings.json; it is read once and never written, so a copy of those still running does no harm.
QString Settings::file() { return dir() + "/config.json"; }

static QJsonObject readJson(const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
}

Settings Settings::load() {
    Settings s;
    // handed over by "Restart to apply scale", so a restart keeps them even if the disk does not
    const QByteArray carried = qgetenv("ELVE_SETTINGS");
    QJsonObject o = carried.isEmpty() ? readJson(file()) : QJsonDocument::fromJson(carried).object();
    if (o.isEmpty()) {
        o = readJson(dir() + "/settings.json");
        if (o["theme"].toString() == "system") o.remove("theme");     // was the old default
    }
    const QString accent = o["accent"].toString();
    if (QColor::isValidColorName(accent)) s.accent = QColor(accent).name();
    s.theme = o["theme"].toString(s.theme);
    s.brightness = qBound(50, o["brightness"].toInt(s.brightness), 160);
    s.scale = qBound(75, o["scale"].toInt(s.scale), 200);
    s.transparency = qBound(0, o["transparency"].toInt(s.transparency), 90);
    s.blur = o["blur"].toBool(s.blur);
    s.showProcessDiskIO = o["showProcessDiskIO"].toBool(s.showProcessDiskIO);
    s.showProcessGPU = o["showProcessGPU"].toBool(s.showProcessGPU);
    s.keepMonitoring = o["keepMonitoring"].toBool(s.keepMonitoring);
    s.interval = qBound(1, o["interval"].toInt(s.interval), 30);

    const QJsonObject w = readJson(dir() + "/window.json");
    s.width = qBound(1000, w["width"].toInt(s.width), 10000);
    s.height = qBound(600, w["height"].toInt(s.height), 10000);
    s.tab = qMax(0, w["tab"].toInt(s.tab));
    const QJsonArray split = w["logSplit"].toArray();
    if (split.size() == 2) s.logSplit = {split[0].toInt(), split[1].toInt()};
    return s;
}

QByteArray Settings::toJson() const {
    return QJsonDocument(QJsonObject{
        {"theme", theme}, {"accent", accent}, {"brightness", brightness}, {"scale", scale},
        {"transparency", transparency}, {"blur", blur}, {"showProcessDiskIO", showProcessDiskIO},
        {"showProcessGPU", showProcessGPU}, {"keepMonitoring", keepMonitoring}, {"interval", interval}})
        .toJson(QJsonDocument::Compact);
}

static QString lastSaveError;
QString Settings::saveError() { return lastSaveError; }

static bool write(const QString &path, const QByteArray &data, QString *error) {
    QDir().mkpath(Settings::dir());
    QSaveFile f(path);                              // replaced in one step, never left half written
    if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size() && f.commit()) return true;
    if (error) *error = "Could not save " + path + ": " + f.errorString();
    return false;
}

bool Settings::save() const {
    lastSaveError.clear();
    if (write(file(), toJson(), &lastSaveError)) return true;
    qWarning("%s", qPrintable(lastSaveError));
    return false;
}

void Settings::saveState() const {
    write(dir() + "/window.json", QJsonDocument(QJsonObject{{"width", width}, {"height", height}, {"tab", tab},
          {"logSplit", QJsonArray{logSplit.value(0), logSplit.value(1)}}}).toJson(), nullptr);
}

namespace theme {

static Settings current;
static Colors active;

static Colors make(const char *window, const char *raised, const char *text, const char *muted, const char *line,
                   const char *accent) {
    return {QColor(window), QColor(raised), QColor(text), QColor(muted), QColor(line), QColor(accent)};
}
static QColor mix(const QColor &a, const QColor &b, double t) {
    return QColor(int(a.red() + (b.red() - a.red()) * t), int(a.green() + (b.green() - a.green()) * t),
                  int(a.blue() + (b.blue() - a.blue()) * t));
}

QList<QPair<QString, QString>> list() {
    return {{"dark", "Dark"}, {"system", "System colors"}, {"light", "Light"}, {"nord", "Nord"},
            {"dracula", "Dracula"}, {"solarized", "Solarized Light"}};
}

Colors kdeColors(const QString &path) {
    QHash<QString, QColor> found;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        QString group;
        for (const QString &raw : QString::fromUtf8(f.readAll()).split('\n')) {
            const QString line = raw.trimmed();
            if (line.startsWith('[')) {
                group = line;
                continue;
            }
            const QStringList rgb = line.section('=', 1).split(',');
            if (rgb.size() >= 3)
                found[group + line.section('=', 0, 0)] = QColor(rgb[0].toInt(), rgb[1].toInt(), rgb[2].toInt());
        }
    }
    Colors c;
    c.window = found.value("[Colors:Window]BackgroundNormal");
    c.text = found.value("[Colors:Window]ForegroundNormal");
    c.raised = found.value("[Colors:View]BackgroundNormal", c.window);
    c.accent = found.value("[General]AccentColor", found.value("[Colors:Selection]BackgroundNormal", QColor("#3daee9")));
    if (!c.window.isValid() || !c.text.isValid()) return {};
    c.muted = mix(c.text, c.window, 0.4);
    c.line = mix(c.window, c.text, 0.18);
    return c;
}

static QVariant portal(const QString &key) {
    QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
                                                    "org.freedesktop.portal.Settings", "Read");
    m << "org.freedesktop.appearance" << key;
    const QDBusMessage r = QDBusConnection::sessionBus().call(m, QDBus::Block, 500);
    if (r.type() != QDBusMessage::ReplyMessage || r.arguments().isEmpty()) return {};
    QVariant v = r.arguments().first();
    while (v.userType() == qMetaTypeId<QDBusVariant>()) v = v.value<QDBusVariant>().variant();
    return v;
}

static QString kdeFile() {
    const QString base = qEnvironmentVariable("XDG_CONFIG_HOME");
    return (base.isEmpty() ? QDir::homePath() + "/.config" : base) + "/kdeglobals";
}

static Colors systemColors() {
    if (qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains("KDE", Qt::CaseInsensitive)) {
        const Colors kde = kdeColors(kdeFile());
        if (kde.window.isValid()) return kde;
    }
    const uint scheme = portal("color-scheme").toUInt();            // 1 dark, 2 light
    const bool dark = scheme ? scheme == 1 : qApp->styleHints()->colorScheme() != Qt::ColorScheme::Light;
    Colors c = colors(dark ? "dark" : "light");
    c.accent = QColor("#3584e4");
    const QVariant accent = portal("accent-color");
    if (accent.userType() == qMetaTypeId<QDBusArgument>()) {
        const QDBusArgument a = accent.value<QDBusArgument>();
        double r = -1, g = -1, b = -1;
        a.beginStructure();
        a >> r >> g >> b;
        a.endStructure();
        if (r >= 0 && r <= 1 && g >= 0 && g <= 1 && b >= 0 && b <= 1) c.accent = QColor::fromRgbF(r, g, b);
    }
    return c;
}

Colors colors(const QString &id) {
    if (id == "system") return systemColors();
    if (id == "light") return make("#f3f4f6", "#ffffff", "#1d1f23", "#5f6570", "#d4d7dd", "#2f6fde");
    if (id == "nord") return make("#2e3440", "#3b4252", "#eceff4", "#a3adc2", "#4c566a", "#88c0d0");
    if (id == "dracula") return make("#282a36", "#343746", "#f8f8f2", "#a4a8c4", "#44475a", "#bd93f9");
    if (id == "solarized") return make("#fdf6e3", "#eee8d5", "#073642", "#586e75", "#d9d2bd", "#268bd2");
    return make("#1e1e1e", "#262627", "#e0e0e0", "#999999", "#404040", "#d28616");
}

static QColor shade(QColor c) {          // brightness setting
    const int d = (current.brightness - 100) * 6 / 10;
    return QColor(qBound(0, c.red() + d, 255), qBound(0, c.green() + d, 255), qBound(0, c.blue() + d, 255));
}

QColor accent() { return active.accent; }
QColor background() { return active.window; }
QColor text() { return active.text; }
QColor muted() { return active.muted; }
QColor line() { return active.line; }
bool isDark() { return active.window.lightness() < 128; }

SystemWatcher::SystemWatcher(QObject *parent, std::function<void()> changed) : QObject(parent), changed_(changed) {
    QDBusConnection::sessionBus().connect("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop",
        "org.freedesktop.portal.Settings", "SettingChanged", this, SLOT(portalChanged(QString)));
    auto *files = new QFileSystemWatcher(this);
    files->addPath(kdeFile());
    connect(files, &QFileSystemWatcher::fileChanged, this, [this, files] {
        QTimer::singleShot(300, this, [this, files] {   // KDE replaces the file, so watch the new one
            files->addPath(kdeFile());
            changed_();
        });
    });
}

void SystemWatcher::portalChanged(const QString &space) {
    if (space == "org.freedesktop.appearance") changed_();
}

static QString rgba(const QColor &c, int alpha) {
    return QString("rgba(%1,%2,%3,%4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(alpha);
}

void apply(const Settings &s) {
    current = s;
    active = colors(s.theme);
    if (!s.accent.isEmpty()) active.accent = QColor(s.accent);
    active.window = shade(active.window);
    active.raised = shade(active.raised);
    active.line = shade(active.line);
    QPalette p;
    p.setColor(QPalette::Window, active.window);
    p.setColor(QPalette::WindowText, active.text);
    p.setColor(QPalette::Base, active.raised);
    p.setColor(QPalette::AlternateBase, active.window);
    p.setColor(QPalette::Text, active.text);
    p.setColor(QPalette::Button, active.raised);
    p.setColor(QPalette::ButtonText, active.text);
    p.setColor(QPalette::Highlight, active.accent);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::ToolTipBase, active.raised);
    p.setColor(QPalette::ToolTipText, active.text);
    p.setColor(QPalette::PlaceholderText, active.muted);
    QApplication::setPalette(p);

    QString css = R"(
    QWidget { color: @text; font-size: 13px; }
    QDialog, QMessageBox, QInputDialog { background: @raised; }
    QFrame#panel, QFrame#card { background: @o11; border: 1px solid @line; border-radius: 14px; }
    QFrame#top { background: @o14; border: 1px solid @line; border-radius: 22px; }
    QFrame#stat { background: @field; border: 1px solid @line; border-radius: 10px; }
    QFrame#stat:hover { border-color: @accent; background: @o18; }
    QFrame#stat QLabel { border: none; background: transparent; }
    QFrame#panel QLabel, QFrame#card QLabel { border: none; background: transparent; }
    QLabel#statTitle { color: @muted; font-size: 12px; font-weight: 800; }
    QLabel#heading { font-size: 15px; font-weight: 700; }
    QLabel#note { color: @muted; font-size: 12px; }
    QLabel#statValue { color: @accent; font-size: 17px; font-weight: 600; }
    QLabel#value { font-weight: 600; }
    QListWidget#sidebar { background: transparent; border: none; outline: none; }
    QListWidget#sidebar::item { padding: 10px 14px; border-radius: 8px; margin: 2px 4px; }
    QListWidget#sidebar::item:hover { background: @o18; }
    QListWidget#sidebar::item:selected { background: @accent90; color: @text; }
    QTableView, QPlainTextEdit, QListWidget { background: @in30; border: 1px solid @line;
        border-radius: 10px; padding: 2px; selection-background-color: @accent90; selection-color: @text; }
    QHeaderView { background: transparent; border: none; }
    QHeaderView::section { background: @o14; border: none; padding: 7px; font-weight: 600; }
    QHeaderView::section:first { border-top-left-radius: 8px; }
    QHeaderView::section:last { border-top-right-radius: 8px; }
    QTableCornerButton::section { background: transparent; border: none; }
    QScrollArea, QScrollArea > QWidget > QWidget { background: transparent; border: none; }

    QScrollBar:vertical { background: transparent; width: 10px; margin: 2px; }
    QScrollBar:horizontal { background: transparent; height: 10px; margin: 2px; }
    QScrollBar::handle { background: rgba(160,160,160,80); border-radius: 3px; }
    QScrollBar::handle:vertical { min-height: 36px; }
    QScrollBar::handle:horizontal { min-width: 36px; }
    QScrollBar::handle:hover { background: @accent200; }
    QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; border: none; background: none; }
    QScrollBar::add-page, QScrollBar::sub-page { background: none; }
    QAbstractScrollArea::corner { background: transparent; border: none; }

    QLineEdit, QComboBox, QSpinBox { background: @in30; border: 1px solid @line; border-radius: 8px;
        padding: 6px 10px; }
    QLineEdit:focus, QComboBox:focus, QSpinBox:focus { border-color: @accent; }
    QComboBox::drop-down { border: none; width: 24px; }
    QComboBoxPrivateContainer { background: transparent; border: none; }
    QComboBox QAbstractItemView { background: @raised; border: 1px solid @line; border-radius: 10px;
        padding: 4px; outline: none; }
    QMenu { background: @raised; border: 1px solid @line; border-radius: 12px; padding: 6px; }
    QMenu::item { padding: 7px 24px; border-radius: 7px; background: transparent; }
    QMenu::item:selected { background: @accent110; }
    QMenu::item:disabled { color: #777777; }
    QMenu::separator { height: 1px; background: @line; margin: 5px 8px; }
    QToolTip { background: @raised; color: @text; border: 1px solid @line; border-radius: 8px; padding: 5px 8px; }

    QPushButton { background: @accent80; border: none; border-radius: 8px; padding: 7px 16px; }
    QPushButton:hover, QPushButton:checked { background: @accent200; }
    QPushButton:disabled { background: rgba(120,120,120,50); color: #777777; }
    QPushButton#danger { background: #7a3434; color: white; }
    QPushButton#danger:hover { background: #b93232; }
    QPushButton#danger:disabled { background: rgba(150,60,60,90); color: @muted; }
    QPushButton#close { background: #7a3434; color: white; font-size: 16px; padding: 4px 12px; }
    QPushButton#close:hover { background: #b93232; }
    QSlider::groove:horizontal { height: 6px; background: @line; border-radius: 3px; }
    QSlider::sub-page:horizontal { background: @accent; border-radius: 3px; }
    QSlider::handle:horizontal { width: 16px; margin: -5px 0; border-radius: 8px; background: @text; }
    QTabWidget::pane { border: none; }
    QTabBar::tab { background: transparent; padding: 7px 16px; border-bottom: 2px solid transparent; }
    QTabBar::tab:selected { border-bottom-color: @accent; }
    QProgressBar { background: @in60; border: none; border-radius: 4px; max-height: 8px; }
    QProgressBar::chunk { background: @accent; border-radius: 4px; }
    QSplitter::handle { background: transparent; }
    QSplitter::handle:horizontal { width: 8px; }
    QSplitter::handle:vertical { height: 8px; }
    QSplitter::handle:hover { background: @accent80; border-radius: 3px; }
    )";
    const QColor a = accent(), o = isDark() ? QColor(255, 255, 255) : QColor(0, 0, 0);
    // longest names first, so "@accent" does not eat "@accent90"
    css.replace("@accent200", rgba(a, 200)).replace("@accent110", rgba(a, 110)).replace("@accent90", rgba(a, 90))
       .replace("@accent80", rgba(a, 80)).replace("@accent", a.name())
       .replace("@o11", rgba(o, 11)).replace("@o14", rgba(o, 14)).replace("@o18", rgba(o, 18))
       .replace("@in30", isDark() ? "rgba(0,0,0,30)" : "rgba(255,255,255,150)")
       .replace("@in60", isDark() ? "rgba(0,0,0,60)" : "rgba(255,255,255,210)")
       // the colour of the tables and inputs, as an opaque one for things that sit on a panel
       .replace("@field", mix(active.window, isDark() ? QColor(0, 0, 0) : QColor(255, 255, 255),
                              (isDark() ? 30 : 150) / 255.0).name())
       .replace("@raised", active.raised.name()).replace("@muted", muted().name())
       .replace("@text", text().name()).replace("@line", line().name());
    qApp->setStyleSheet(css);
}

Style::Style() : QProxyStyle("Fusion") {}

void Style::polish(QWidget *w) {
    QProxyStyle::polish(w);
    if (w->inherits("QMenu") || w->inherits("QComboBoxPrivateContainer") || w->inherits("QTipLabel")) {
        if (!w->testAttribute(Qt::WA_TranslucentBackground) && !w->isVisible()) {
            w->setWindowFlags(w->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
            w->setAttribute(Qt::WA_TranslucentBackground);
        }
    }
}

}
