// Asynchronous commands without a shell, with a sudo password prompt when needed.
#pragma once
#include <QObject>
#include <QStringList>
#include <functional>

class QWidget;

struct Result { int code = 0; QString out, err; };
using Done = std::function<void(const Result &)>;

class Runner : public QObject {
public:
    // done is skipped if `owner` has been destroyed in the meantime
    void run(const QStringList &argv, QObject *owner, Done done, const QByteArray &input = {}, int seconds = 30);
    // as root: directly, via passwordless sudo, or after asking for the password
    void privileged(const QStringList &argv, QObject *owner, Done done, const QByteArray &input = {});
    std::function<bool(const QString &command, QString *password)> askPassword;   // replaceable in tests
    Runner();
};

bool report(QWidget *parent, const Result &r, const QString &success);
bool confirm(QWidget *parent, const QString &question);
