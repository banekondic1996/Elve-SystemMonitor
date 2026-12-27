#include <QApplication>
#include <QIcon>
#include <csignal>

#include "mainwindow.h"

int main(int argc, char **argv) {
    // UI scale must be in place before Qt starts. ELVE_SCALE marks a value we set ourselves,
    // so a restarted copy does not inherit a stale one.
    if (qEnvironmentVariableIsSet("ELVE_SCALE")) {
        qunsetenv("QT_SCALE_FACTOR");
        qunsetenv("ELVE_SCALE");
    }
    const int scale = Settings::load().scale;
    if (scale != 100 && !qEnvironmentVariableIsSet("QT_SCALE_FACTOR")) {
        qputenv("QT_SCALE_FACTOR", QByteArray::number(scale / 100.0));
        qputenv("ELVE_SCALE", "1");
    }

    // inside the AppImage, plugins of the system's Qt must not be mixed with the bundled one
    if (qEnvironmentVariableIsSet("APPDIR")) {
        qunsetenv("QT_PLUGIN_PATH");
        qunsetenv("QT_QPA_PLATFORMTHEME");
        qunsetenv("QT_STYLE_OVERRIDE");
    }

    QApplication app(argc, argv);
    app.setApplicationName("Elve System Monitor");
    app.setApplicationVersion("2.2.0");
    app.setDesktopFileName("elve-monitor");
    app.setStyle(new theme::Style);
    app.setWindowIcon(QIcon(":/elve-monitor.png"));
    if (app.arguments().contains("--version")) {
        printf("elve-monitor %s (Qt %s)\n", qPrintable(app.applicationVersion()), qVersion());
        return 0;
    }
    std::signal(SIGINT, SIG_DFL);
    MainWindow window;
    if (qEnvironmentVariableIsSet("ELVE_SETTINGS")) {
        window.ctx.settings.save();           // and not handed on to anything we start
        qunsetenv("ELVE_SETTINGS");
    }
    window.show();
    return app.exec();
}
