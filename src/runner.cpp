#include "runner.h"

#include <QApplication>
#include <QInputDialog>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QTimer>
#include <unistd.h>

Runner::Runner() {
    askPassword = [](const QString &command, QString *password) {
        bool ok = false;
        *password = QInputDialog::getText(QApplication::activeWindow(), "Administrator password",
                                          "sudo password needed to run:\n" + command, QLineEdit::Password, {}, &ok);
        return ok;
    };
}

void Runner::run(const QStringList &argv, QObject *owner, Done done, const QByteArray &input, int seconds) {
    auto *p = new QProcess(this);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("LC_ALL", "C.UTF-8");
    env.insert("PROCPS_USERLEN", "32");
    env.insert("PROCPS_FROMLEN", "46");
    // system tools must not load the libraries bundled in the AppImage
    if (!env.value("APPDIR").isEmpty()) env.remove("LD_LIBRARY_PATH");
    p->setProcessEnvironment(env);
    const QPointer<QObject> guard(owner);
    auto finish = [p, guard, done](const Result &r) {
        if (p->property("done").toBool()) return;
        p->setProperty("done", true);
        p->deleteLater();
        if (guard) done(r);
    };
    connect(p, &QProcess::finished, this, [p, finish](int code, QProcess::ExitStatus status) {
        finish({status == QProcess::NormalExit ? code : -1, QString::fromUtf8(p->readAllStandardOutput()),
                QString::fromUtf8(p->readAllStandardError())});
    });
    const QString program = argv.first();
    connect(p, &QProcess::errorOccurred, this, [finish, program](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) finish({127, {}, program + ": command not found"});
    });
    p->start(program, argv.mid(1));
    if (!input.isEmpty()) p->write(input);
    p->closeWriteChannel();
    QTimer::singleShot(seconds * 1000, p, [p] { p->kill(); });
}

void Runner::privileged(const QStringList &argv, QObject *owner, Done done, const QByteArray &input) {
    if (geteuid() == 0) return run(argv, owner, done, input, 60);
    run(QStringList{"sudo", "-n", "--"} + argv, owner, [this, argv, owner, done, input](const Result &r) {
        if (!r.code || !r.err.contains("password is required")) return done(r);
        QString password;
        if (!askPassword(argv.join(' '), &password)) return done({1, {}, "Cancelled"});
        run(QStringList{"sudo", "-S", "-k", "-p", "", "--"} + argv, owner, done, password.toUtf8() + '\n' + input, 60);
    }, input, 60);
}

bool report(QWidget *parent, const Result &r, const QString &success) {
    if (r.code == 0) {
        QMessageBox::information(parent, "Done", success);
        return true;
    }
    if (r.err != "Cancelled")
        QMessageBox::warning(parent, "Failed", r.err.trimmed().isEmpty()
                             ? QString("Command exited with code %1").arg(r.code) : r.err.trimmed());
    return false;
}

bool confirm(QWidget *parent, const QString &question) {
    return QMessageBox::question(parent, "Confirm", question) == QMessageBox::Yes;
}
