// Readers for /proc, /sys and cgroups, plus parsers for ss and w. QtCore only.
#pragma once
#include <QHash>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

namespace collect {

using Rows = QVector<QVariantMap>;

QString readFile(const QString &path);
qlonglong readNumber(const QString &path, qlonglong fallback = 0);

struct CpuSample { double total = 0; QMap<int, double> cores; double ctxtPerSec = 0; };

class Cpu {
public:
    Cpu();
    void reset();
    CpuSample sample();
    static QMap<int, double> frequencies();   // core -> GHz, empty if not reported
    QString model;
    int logical = 1, physical = 1;
    double maxGhz = 0;
private:
    QHash<QString, QPair<quint64, quint64>> prev_;
    quint64 ctxt_ = 0;
    qint64 ctxtTime_ = 0;
};

QHash<QString, quint64> memInfo();            // bytes
int processCount();
QPair<int, int> threadCounts();               // running, total

class Rate {                                  // growing counters -> per-second rates
public:
    void reset() { time_ = 0; }
    QPair<double, double> update(quint64 a, quint64 b);
private:
    qint64 time_ = 0;
    quint64 a_ = 0, b_ = 0;
};

QPair<quint64, quint64> netBytes();           // rx, tx
QPair<quint64, quint64> diskBytes();          // read, written
double temperature();                         // °C, or -1
Rows sensors(const QString &sys = "/sys");  // every temperature the kernel reports
double amdGpuBusy();                          // %, or -1

class Processes {
public:
    void reset();
    Rows scan(bool wantIo = false);
private:
    struct Prev { quint64 ticks, start; qint64 time; };
    struct Io { quint64 read, write, start; qint64 time; };
    QHash<int, Prev> cpu_;
    QHash<int, Io> io_;
    QHash<uint, QString> users_;
};

class Threads {
public:
    Rows scan(int pid);
private:
    int pid_ = -1;
    QHash<int, QPair<quint64, qint64>> prev_;
};

struct GpuUse { double gpu = 0; quint64 vram = 0; };

class FdinfoGpu {                             // per-process GPU use from DRM fdinfo
public:
    void reset();
    QHash<int, GpuUse> sample();
private:
    QVector<QPair<int, QString>> clients_;
    QHash<QString, QPair<quint64, qint64>> prev_;
    qint64 scanned_ = 0;
};

Rows parseSs(const QString &text);             // one row per socket

class Connections {                           // per (IP, app) rates from `ss -tuinpH`
public:
    void reset() { prev_.clear(); time_ = 0; }
    Rows update(const QString &ssOutput, qint64 nowMs);
private:
    QHash<QString, QPair<quint64, quint64>> prev_;
    qint64 time_ = 0;
};

bool showStorage(const QString &device, const QByteArray &fsType);
QStringList logFiles(const QString &root = "/var/log");
QVariantMap parseLogLine(const QString &line, const QString &fallbackApp);    // time, app, msg
Rows parseW(const QString &text);              // keys are the header names of `w`
bool killableTty(const QString &tty);

// CPU limits are cgroups named elve_<pid>; the kernel is the source of truth.
struct Limit { QString group; int percent = 0; QList<int> pids; };
QVector<Limit> limits(const QString &root = "/sys/fs/cgroup");
QString cgroupOf(int pid);                    // path below the cgroup root, e.g. "/user.slice/x"

// Network blocks are cgroups no-internet/<app>; a firewall rule drops what no-internet sends.
QString cgroup2Root();                        // /sys/fs/cgroup, or .../unified on hybrid systems
QString blockName(const QString &app);        // the app name as a cgroup name
struct Block { QString name; QList<int> pids; };
QVector<Block> blocks(const QString &root);
QList<int> appProcesses(const QList<int> &seeds);   // everything that belongs to the same app

// cron: [(line index, schedule, command)] without comments and variables
struct CronJob { int line; QString schedule, command; };
QVector<CronJob> cronJobs(const QStringList &lines);
QString desktopQuote(const QString &arg);      // one argument of an Exec= line
QMap<QString, QString> desktopEntry(const QString &text);

}
