#include "collect.h"

#include <QDateTime>
#include <algorithm>
#include <QDir>
#include <QFileInfo>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QRegularExpression>
#include <QSet>
#include <dirent.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace collect {

static qint64 now() {
    static QElapsedTimer t = [] { QElapsedTimer e; e.start(); return e; }();
    return t.elapsed() + 1;
}

QString readFile(const QString &path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    return QString::fromUtf8(f.readAll());
}

qlonglong readNumber(const QString &path, qlonglong fallback) {
    bool ok = false;
    const qlonglong v = readFile(path).trimmed().toLongLong(&ok);
    return ok ? v : fallback;
}

static QStringList words(const QString &s) {
    static const QRegularExpression ws("\\s+");
    return s.split(ws, Qt::SkipEmptyParts);
}

static QStringList entries(const QString &dir) {
    return QDir(dir).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::System);
}

static QList<int> pids() {
    QList<int> out;
    if (DIR *d = opendir("/proc")) {
        while (dirent *e = readdir(d)) {
            const int pid = atoi(e->d_name);
            if (pid > 0) out << pid;
        }
        closedir(d);
    }
    return out;
}

// ---------------------------------------------------------------- CPU
static QStringList cpuDirs() {
    QStringList out;
    static const QRegularExpression re("^cpu\\d+$");
    for (const QString &n : entries("/sys/devices/system/cpu"))
        if (re.match(n).hasMatch()) out << n;
    return out;
}

Cpu::Cpu() {
    QSet<QString> topology;
    QString phys = "0";
    for (const QString &line : readFile("/proc/cpuinfo").split('\n')) {
        const QString key = line.section(':', 0, 0).trimmed(), val = line.section(':', 1).trimmed();
        if (key == "model name") model = val;
        else if (key == "physical id") phys = val;
        else if (key == "core id") topology.insert(phys + ":" + val);
    }
    logical = int(sysconf(_SC_NPROCESSORS_ONLN));
    physical = topology.isEmpty() ? logical : topology.size();
    for (const QString &c : cpuDirs())
        maxGhz = qMax(maxGhz, readNumber("/sys/devices/system/cpu/" + c + "/cpufreq/cpuinfo_max_freq") / 1e6);
}

void Cpu::reset() {
    prev_.clear();
    ctxtTime_ = 0;
}

CpuSample Cpu::sample() {
    CpuSample s;
    quint64 ctxt = 0;
    for (const QString &line : readFile("/proc/stat").split('\n')) {
        const QStringList p = words(line);
        if (p.size() > 8 && p[0].startsWith("cpu")) {
            quint64 total = 0;
            for (int i = 1; i <= 8; ++i) total += p[i].toULongLong();
            const quint64 idle = p[4].toULongLong() + p[5].toULongLong();
            double pct = 0;
            if (prev_.contains(p[0]) && total > prev_[p[0]].first)
                pct = 100.0 * (1.0 - double(qint64(idle - prev_[p[0]].second)) / double(total - prev_[p[0]].first));
            pct = qBound(0.0, pct, 100.0);
            prev_[p[0]] = {total, idle};
            if (p[0] == "cpu") s.total = pct;
            else s.cores[p[0].mid(3).toInt()] = pct;
        } else if (p.size() > 1 && p[0] == "ctxt") {
            ctxt = p[1].toULongLong();
        }
    }
    const qint64 t = now();
    if (ctxtTime_ && t > ctxtTime_) s.ctxtPerSec = double(ctxt - ctxt_) * 1000.0 / double(t - ctxtTime_);
    ctxt_ = ctxt;
    ctxtTime_ = t;
    return s;
}

QMap<int, double> Cpu::frequencies() {
    QMap<int, double> out;
    for (const QString &c : cpuDirs()) {
        const qlonglong khz = readNumber("/sys/devices/system/cpu/" + c + "/cpufreq/scaling_cur_freq");
        if (khz > 0) out[c.mid(3).toInt()] = khz / 1e6;
    }
    if (!out.isEmpty()) return out;
    int n = 0;
    for (const QString &line : readFile("/proc/cpuinfo").split('\n'))
        if (line.startsWith("cpu MHz")) out[n++] = line.section(':', 1).trimmed().toDouble() / 1000.0;
    return out;
}

QHash<QString, quint64> memInfo() {
    QHash<QString, quint64> out;
    for (const QString &line : readFile("/proc/meminfo").split('\n')) {
        const QStringList p = words(line);
        if (p.size() >= 2)
            out[p[0].chopped(1)] = p[1].toULongLong() * (p.size() > 2 ? 1024 : 1);
    }
    return out;
}

int processCount() { return pids().size(); }

QPair<int, int> threadCounts() {
    const QStringList p = words(readFile("/proc/loadavg"));
    if (p.size() < 4) return {0, 0};
    return {p[3].section('/', 0, 0).toInt(), p[3].section('/', 1).toInt()};
}

// ---------------------------------------------------------------- counters and sensors
QPair<double, double> Rate::update(quint64 a, quint64 b) {
    const qint64 t = now();
    QPair<double, double> out{0, 0};
    if (time_ && t > time_) {
        const double dt = (t - time_) / 1000.0;
        out = {a >= a_ ? (a - a_) / dt : 0, b >= b_ ? (b - b_) / dt : 0};
    }
    time_ = t;
    a_ = a;
    b_ = b;
    return out;
}

QPair<quint64, quint64> netBytes() {
    QStringList all, real;
    for (const QString &n : entries("/sys/class/net")) {
        if (n == "lo") continue;
        all << n;
        if (QFile::exists("/sys/class/net/" + n + "/device")) real << n;
    }
    quint64 rx = 0, tx = 0;
    for (const QString &n : real.isEmpty() ? all : real) {
        rx += readNumber("/sys/class/net/" + n + "/statistics/rx_bytes");
        tx += readNumber("/sys/class/net/" + n + "/statistics/tx_bytes");
    }
    return {rx, tx};
}

QPair<quint64, quint64> diskBytes() {
    quint64 rd = 0, wr = 0;
    for (const QString &dev : entries("/sys/block")) {
        if (!QFile::exists("/sys/block/" + dev + "/device")) continue;
        const QStringList p = words(readFile("/sys/block/" + dev + "/stat"));
        if (p.size() > 6) {
            rd += p[2].toULongLong() * 512;
            wr += p[6].toULongLong() * 512;
        }
    }
    return {rd, wr};
}

double temperature() {
    static const QStringList wanted{"coretemp", "k10temp", "zenpower", "cpu_thermal"};
    for (const QString &h : entries("/sys/class/hwmon")) {
        const QString base = "/sys/class/hwmon/" + h;
        if (wanted.contains(readFile(base + "/name").trimmed())) {
            const qlonglong v = readNumber(base + "/temp1_input");
            if (v > 0) return v / 1000.0;
        }
    }
    double fallback = -1;
    for (const QString &z : entries("/sys/class/thermal")) {
        if (!z.startsWith("thermal_zone")) continue;
        const qlonglong v = readNumber("/sys/class/thermal/" + z + "/temp");
        if (v <= 0) continue;
        if (readFile("/sys/class/thermal/" + z + "/type").trimmed() == "x86_pkg_temp") return v / 1000.0;
        if (fallback < 0) fallback = v / 1000.0;
    }
    return fallback;
}

Rows sensors(const QString &sys) {
    const auto text = [](const QString &p) { return readFile(p).trimmed(); };
    const auto degrees = [](const QString &p) {       // millidegrees; drivers use silly values for "no limit"
        bool ok = false;
        const double v = readFile(p).trimmed().toDouble(&ok) / 1000;
        return ok && v > -40 && v < 200 ? QVariant(v) : QVariant();
    };
    static const QMap<QString, QString> known{
        {"coretemp", "CPU"}, {"k10temp", "CPU"}, {"zenpower", "CPU"}, {"cpu_thermal", "CPU"}, {"amdgpu", "AMD GPU"},
        {"radeon", "AMD GPU"}, {"nouveau", "NVIDIA GPU"}, {"i915", "Intel GPU"}, {"xe", "Intel GPU"},
        {"nvme", "NVMe drive"}, {"drivetemp", "Drive"}, {"acpitz", "Motherboard (ACPI)"}, {"spd5118", "Memory module"},
        {"jc42", "Memory module"}};
    const auto deviceName = [](const QString &chip) {
        if (chip.startsWith("iwlwifi") || chip.startsWith("mt7") || chip.startsWith("ath")) return QString("Wi-Fi");
        return known.value(chip, chip);
    };
    Rows rows;
    QStringList chips;
    const QString hwmon = sys + "/class/hwmon/";
    for (const QString &h : QDir(hwmon).entryList({"hwmon*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString base = hwmon + h + "/", chip = text(base + "name");
        QString model = text(base + "device/model");
        if (model.isEmpty()) model = QFileInfo(base + "device").canonicalFilePath().section('/', -1);
        for (const QString &file : QDir(base).entryList({"temp*_input"}, QDir::Files, QDir::Name)) {
            const QVariant temp = degrees(base + file);
            if (!temp.isValid()) continue;
            const QString n = file.section('_', 0, 0), label = text(base + n + "_label");
            rows << QVariantMap{{"key", h + "/" + n}, {"device", deviceName(chip)}, {"model", model}, {"chip", chip},
                                {"sensor", label.isEmpty() ? n : label}, {"temp", temp},
                                {"high", degrees(base + n + "_max")}, {"crit", degrees(base + n + "_crit")}};
            chips << chip;
        }
    }
    const QString thermal = sys + "/class/thermal/";
    for (const QString &z : QDir(thermal).entryList({"thermal_zone*"}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString type = text(thermal + z + "/type");
        const QVariant temp = degrees(thermal + z + "/temp");
        if (!temp.isValid() || chips.contains(type)) continue;      // already listed by its hwmon chip
        rows << QVariantMap{{"key", z}, {"device", deviceName(type)}, {"model", ""}, {"chip", type},
                            {"sensor", z}, {"temp", temp}};
    }
    // hwmon entries without a limit must show a dash, not an empty cell
    for (QVariantMap &r : rows)
        for (const char *k : {"high", "crit"})
            if (!r.value(k).isValid()) r.remove(k);
    return rows;
}

double amdGpuBusy() {
    double sum = 0;
    int n = 0;
    for (const QString &c : entries("/sys/class/drm")) {
        const qlonglong v = readNumber("/sys/class/drm/" + c + "/device/gpu_busy_percent", -1);
        if (c.startsWith("card") && !c.contains('-') && v >= 0) {
            sum += v;
            ++n;
        }
    }
    return n ? sum / n : -1;
}

// ---------------------------------------------------------------- processes
// Splits a /proc/.../stat line into comm and the fields after it.
static QStringList statFields(const QString &text, QString *comm) {
    const int a = text.indexOf('('), b = text.lastIndexOf(')');
    if (a < 0 || b < a) return {};
    if (comm) *comm = text.mid(a + 1, b - a - 1);
    return words(text.mid(b + 2));
}

void Processes::reset() {
    cpu_.clear();
    io_.clear();
}

Rows Processes::scan(bool wantIo) {
    static const double hz = double(sysconf(_SC_CLK_TCK));
    static const quint64 page = quint64(sysconf(_SC_PAGESIZE));
    Rows rows;
    QHash<int, Prev> cpuNow;
    QHash<int, Io> ioNow;
    const qint64 t = now();
    for (int pid : pids()) {
        const QString base = "/proc/" + QString::number(pid);
        QString comm;
        const QStringList f = statFields(readFile(base + "/stat"), &comm);
        struct stat st;
        if (f.size() < 37 || ::stat(base.toLocal8Bit().constData(), &st) != 0) continue;
        QStringList argv = readFile(base + "/cmdline").split(QChar(0), Qt::SkipEmptyParts);
        QString name = comm;
        if (!argv.isEmpty()) {
            QString exe = argv.first().section(" --", 0, 0);
            while (exe.endsWith(':')) exe.chop(1);
            exe = exe.section('/', -1);
            if (exe.startsWith(comm)) name = exe;   // comm is cut at 15 characters
        }
        if (!users_.contains(st.st_uid)) {
            const passwd *pw = getpwuid(st.st_uid);
            users_[st.st_uid] = pw ? QString::fromLocal8Bit(pw->pw_name) : QString::number(st.st_uid);
        }
        const quint64 ticks = f[11].toULongLong() + f[12].toULongLong(), start = f[19].toULongLong();
        cpuNow[pid] = {ticks, start, t};
        double cpu = 0;
        const auto old = cpu_.constFind(pid);
        if (old != cpu_.constEnd() && old->start == start && t > old->time && ticks >= old->ticks)
            cpu = double(ticks - old->ticks) / hz / ((t - old->time) / 1000.0) * 100.0;
        QVariantMap row{{"pid", pid}, {"name", name}, {"cpu", cpu}, {"mem", f[21].toULongLong() * page},
                        {"threads", f[17].toInt()}, {"user", users_[st.st_uid]}, {"state", f[0]},
                        {"argv", argv}, {"cmd", argv.isEmpty() ? "[" + comm + "]" : argv.join(' ')}};
        if (wantIo) {
            const QString io = readFile(base + "/io");
            if (!io.isEmpty()) {
                quint64 r = 0, w = 0;
                for (const QString &line : io.split('\n')) {
                    if (line.startsWith("read_bytes:")) r = line.section(':', 1).trimmed().toULongLong();
                    if (line.startsWith("write_bytes:")) w = line.section(':', 1).trimmed().toULongLong();
                }
                ioNow[pid] = {r, w, start, t};
                double rr = 0, wr = 0;
                const auto o = io_.constFind(pid);
                if (o != io_.constEnd() && o->start == start && t > o->time) {
                    rr = r >= o->read ? (r - o->read) / ((t - o->time) / 1000.0) : 0;
                    wr = w >= o->write ? (w - o->write) / ((t - o->time) / 1000.0) : 0;
                }
                row["read"] = rr;
                row["write"] = wr;
            }
        }
        rows << row;
    }
    cpu_ = cpuNow;
    if (wantIo) io_ = ioNow;
    return rows;
}

Rows Threads::scan(int pid) {
    static const double hz = double(sysconf(_SC_CLK_TCK));
    if (pid != pid_) {
        pid_ = pid;
        prev_.clear();
    }
    Rows rows;
    QHash<int, QPair<quint64, qint64>> cur;
    const qint64 t = now();
    const QString dir = QString("/proc/%1/task").arg(pid);
    for (const QString &tid : entries(dir)) {
        QString comm;
        const QStringList f = statFields(readFile(dir + "/" + tid + "/stat"), &comm);
        if (f.size() < 37) continue;
        const int id = tid.toInt();
        const quint64 ticks = f[11].toULongLong() + f[12].toULongLong();
        cur[id] = {ticks, t};
        double cpu = 0;
        if (prev_.contains(id) && t > prev_[id].second && ticks >= prev_[id].first)
            cpu = double(ticks - prev_[id].first) / hz / ((t - prev_[id].second) / 1000.0) * 100.0;
        rows << QVariantMap{{"tid", id}, {"name", comm}, {"state", f[0]}, {"cpu", cpu}, {"core", f[36].toInt()}};
    }
    prev_ = cur;
    return rows;
}

void FdinfoGpu::reset() {
    prev_.clear();
    scanned_ = 0;
}

QHash<int, GpuUse> FdinfoGpu::sample() {
    const qint64 t = now();
    if (!scanned_ || t - scanned_ > 10000) {   // walking every fd is costly
        clients_.clear();
        for (int pid : pids()) {
            const QString dir = QString("/proc/%1/fd").arg(pid);
            for (const QString &fd : entries(dir))
                if (QFile::symLinkTarget(dir + "/" + fd).startsWith("/dev/dri/")) clients_ << qMakePair(pid, fd);
        }
        scanned_ = t;
    }
    QHash<int, GpuUse> out;
    QSet<QString> seen;
    QHash<QString, QPair<quint64, qint64>> cur;
    for (const auto &c : clients_) {
        QHash<QString, QString> info;
        for (const QString &line : readFile(QString("/proc/%1/fdinfo/%2").arg(c.first).arg(c.second)).split('\n'))
            if (line.contains(':')) info[line.section(':', 0, 0)] = line.section(':', 1).trimmed();
        const QString client = info.value("drm-pdev") + "/" + info.value("drm-client-id");
        if (!info.contains("drm-client-id") || seen.contains(client)) continue;
        seen.insert(client);
        GpuUse &use = out[c.first];
        for (auto it = info.constBegin(); it != info.constEnd(); ++it) {
            const QStringList v = words(it.value());
            if (v.isEmpty()) continue;
            if (it.key().startsWith("drm-total-vram") || it.key().startsWith("drm-memory-vram")) {
                const quint64 mult = v.last() == "KiB" ? 1024 : v.last() == "MiB" ? 1048576 : 1;
                use.vram += v.first().toULongLong() * mult;
            } else if (it.key().startsWith("drm-engine-") && v.last() == "ns") {
                const QString key = client + it.key();
                const quint64 ns = v.first().toULongLong();
                cur[key] = {ns, t};
                if (prev_.contains(key) && t > prev_[key].second) {
                    const double pct = (ns - prev_[key].first) / 1e6 / (t - prev_[key].second) * 100.0;
                    use.gpu = qMin(100.0, qMax(use.gpu, pct));
                }
            }
        }
    }
    prev_ = cur;
    return out;
}

// ---------------------------------------------------------------- network
static QString endpointHost(const QString &s) {
    QString host = s.left(s.lastIndexOf(':'));
    host.remove('[').remove(']');
    host = host.section('%', 0, 0);
    if (host.startsWith("::ffff:")) host = host.mid(7);
    return host;
}

Rows parseSs(const QString &text) {
    static const QRegularExpression app("users:\\(\\(\"([^\"]+)\""), sent("\\bbytes_(?:sent|acked):(\\d+)"),
        received("\\bbytes_received:(\\d+)"),
        pid("pid=(\\d+)");
    Rows rows;
    bool skip = true;
    for (const QString &line : text.split('\n')) {
        if (line.trimmed().isEmpty()) continue;
        if (line[0].isSpace()) {                     // TCP info for the socket above
            if (skip || rows.isEmpty()) continue;
            const auto s = sent.match(line), r = received.match(line);
            if (s.hasMatch()) rows.last()["tx"] = s.captured(1).toULongLong();
            if (r.hasMatch()) rows.last()["rx"] = r.captured(1).toULongLong();
            continue;
        }
        const QStringList p = words(line);
        skip = true;
        if (p.size() < 6 || (p[0] != "tcp" && p[0] != "udp")) continue;
        const QString ip = endpointHost(p[5]);
        if (ip == "*" || ip == "0.0.0.0" || ip == "::" || ip == "::1" || ip.startsWith("127.")) continue;
        const auto a = app.match(line);
        skip = false;
        rows << QVariantMap{{"socket", p[0] + p[4] + p[5]}, {"ip", ip}, {"tcp", p[0] == "tcp"},
                            {"app", a.hasMatch() ? a.captured(1) : "unknown"}, {"tx", 0ULL}, {"rx", 0ULL},
                            {"local", p[4]}, {"peer", p[5]}};
        QVariantList pids;
        for (auto it = pid.globalMatch(line); it.hasNext();) pids << it.next().captured(1).toInt();
        rows.last()["pids"] = pids;
    }
    return rows;
}

Rows Connections::update(const QString &out, qint64 nowMs) {
    const double dt = time_ ? (nowMs - time_) / 1000.0 : 0;
    QHash<QString, QPair<quint64, quint64>> cur;
    QMap<QString, QVariantMap> groups;
    for (const QVariantMap &s : parseSs(out)) {
        const QString key = s["ip"].toString() + " " + s["app"].toString();
        QVariantMap &g = groups[key];
        g["key"] = key;
        g["ip"] = s["ip"];
        g["app"] = s["app"];
        QVariantList pids = g.value("pids").toList();
        for (const QVariant &p : s["pids"].toList())
            if (!pids.contains(p)) pids << p;
        g["pids"] = pids;
        g["sockets"] = g.value("sockets").toStringList() << s["local"].toString() + " " + s["peer"].toString();
        if (!s["tcp"].toBool()) continue;            // no byte counters for UDP
        const QString sock = s["socket"].toString();
        const quint64 tx = s["tx"].toULongLong(), rx = s["rx"].toULongLong();
        cur[sock] = {tx, rx};
        double up = g.value("up").toDouble(), down = g.value("down").toDouble();
        if (dt > 0) {
            const auto before = prev_.value(sock, {0, 0});   // new socket: every byte is new
            up += tx > before.first ? (tx - before.first) / dt : 0;
            down += rx > before.second ? (rx - before.second) / dt : 0;
        }
        g["up"] = up;
        g["down"] = down;
    }
    prev_ = cur;
    time_ = nowMs;
    Rows rows;
    for (const QVariantMap &g : groups) rows << g;
    return rows;
}

// ---------------------------------------------------------------- users, limits, cron, desktop files
bool showStorage(const QString &device, const QByteArray &fsType) {
    return device.startsWith("/dev/") && !device.startsWith("/dev/vd") && !device.startsWith("/dev/loop")
           && !device.startsWith("/dev/ram") && !device.startsWith("/dev/zram") && fsType != "squashfs";
}

QStringList logFiles(const QString &root) {
    QStringList out;
    // symlinks are left out: following one with sudo could read a file outside the log folder
    QDirIterator it(root, QDir::Files | QDir::NoSymLinks | QDir::System, QDirIterator::Subdirectories);
    while (it.hasNext() && out.size() < 500) {
        const QString path = it.next(), name = it.fileName();
        if (path.contains("/journal/") || name == "lastlog" || name == "faillog" || name.endsWith(".journal")) continue;
        out << path;
    }
    out.sort();
    return out;
}

QVariantMap parseLogLine(const QString &line, const QString &fallbackApp) {
    static const QRegularExpression
        iso("^(\\d{4}-\\d\\d-\\d\\d)[T ](\\d\\d:\\d\\d:\\d\\d)\\S*\\s+(.*)$"),
        classic("^([A-Z][a-z]{2}\\s+\\d+ \\d\\d:\\d\\d:\\d\\d)\\s+(.*)$"),
        tagged("^\\S+ ([\\w./@()-]+)(?:\\[\\d+\\])?: (.*)$");
    QString time, rest = line, app = fallbackApp;
    auto m = iso.match(line);
    if (m.hasMatch()) {
        time = m.captured(1) + " " + m.captured(2);
        rest = m.captured(3);
    } else if ((m = classic.match(line)).hasMatch()) {
        time = m.captured(1);
        rest = m.captured(2);
    }
    if (!time.isEmpty()) {
        const auto t = tagged.match(rest);        // "host app[pid]: message"
        if (t.hasMatch()) {
            app = t.captured(1);
            rest = t.captured(2);
        }
    }
    return {{"time", time}, {"app", app}, {"msg", rest.simplified().left(300)}};
}

Rows parseW(const QString &text) {
    const QStringList lines = text.split('\n');
    int h = 0;
    while (h < lines.size() && !lines[h].startsWith("USER")) ++h;
    if (h == lines.size()) return {};
    const QStringList header = words(lines[h]);
    const int ttyCol = lines[h].indexOf("TTY"), fromCol = lines[h].indexOf("FROM");
    Rows rows;
    for (const QString &line : lines.mid(h + 1)) {
        if (line.trimmed().isEmpty()) continue;
        QStringList p = words(line);
        // an empty TTY column would shift every later field
        if (fromCol > 0 && line.mid(ttyCol, fromCol - ttyCol).trimmed().isEmpty() && !p.isEmpty()) p.insert(1, "-");
        QVariantMap row;
        for (int i = 0; i < header.size() && i < p.size(); ++i)
            row[header[i]] = i == header.size() - 1 ? p.mid(i).join(' ') : p[i];
        rows << row;
    }
    return rows;
}

bool killableTty(const QString &tty) {
    static const QRegularExpression re("^(pts/\\d+|tty\\w+)$");
    return re.match(tty).hasMatch();
}

QVector<Limit> limits(const QString &root) {
    QVector<Limit> out;
    for (const QString &name : QDir(root).entryList({"elve_*"}, QDir::Dirs)) {
        Limit l;
        l.group = name;
        const QStringList max = words(readFile(root + "/" + name + "/cpu.max"));
        if (max.size() == 2 && max[0] != "max" && max[1].toDouble() > 0)
            l.percent = qRound(max[0].toDouble() / max[1].toDouble() * 100);
        for (const QString &p : words(readFile(root + "/" + name + "/cgroup.procs"))) l.pids << p.toInt();
        out << l;
    }
    return out;
}

QString cgroupOf(int pid) {
    for (const QString &line : readFile(QString("/proc/%1/cgroup").arg(pid)).split('\n'))
        if (line.startsWith("0::")) return line.mid(3);
    return {};
}

QString cgroup2Root() {
    return QFile::exists("/sys/fs/cgroup/cgroup.controllers") ? "/sys/fs/cgroup" : "/sys/fs/cgroup/unified";
}

QString blockName(const QString &app) {
    static const QRegularExpression other("[^A-Za-z0-9_-]");
    return "app-" + QString(app).replace(other, "_").left(60);
}

QVector<Block> blocks(const QString &root) {
    QVector<Block> out;
    const QString base = root + "/no-internet";
    for (const QString &name : QDir(base).entryList({"app-*"}, QDir::Dirs)) {
        Block b;
        b.name = name;
        for (const QString &p : words(readFile(base + "/" + name + "/cgroup.procs"))) b.pids << p.toInt();
        out << b;
    }
    return out;
}

QList<int> appProcesses(const QList<int> &seeds) {
    // programs that run many unrelated things: only the process itself and its children belong together
    static const QRegularExpression shared("/(python[\\d.]*|bash|sh|dash|zsh|fish|node|java|ruby[\\d.]*|perl)$");
    const auto exe = [](int pid) { return QFileInfo(QString("/proc/%1/exe").arg(pid)).symLinkTarget(); };
    const auto owner = [](int pid) { return QFileInfo(QString("/proc/%1").arg(pid)).ownerId(); };
    QHash<int, int> parent;
    for (const QString &d : QDir("/proc").entryList(QDir::Dirs)) {
        const int pid = d.toInt();
        if (pid <= 1) continue;
        const QString stat = readFile("/proc/" + d + "/stat");
        parent[pid] = words(stat.mid(stat.lastIndexOf(')') + 2)).value(1).toInt();
    }
    QSet<int> found;
    for (int pid : seeds) {
        if (!parent.contains(pid)) continue;
        found << pid;
        const QString program = exe(pid);
        if (program.isEmpty() || shared.match(program).hasMatch()) continue;
        for (auto it = parent.constBegin(); it != parent.constEnd(); ++it)
            if (owner(it.key()) == owner(pid) && exe(it.key()) == program) found << it.key();
    }
    for (bool more = true; more;) {                    // and whatever they started
        more = false;
        for (auto it = parent.constBegin(); it != parent.constEnd(); ++it)
            if (!found.contains(it.key()) && found.contains(it.value())) {
                found << it.key();
                more = true;
            }
    }
    found.remove(int(getpid()));
    QList<int> out(found.begin(), found.end());
    std::sort(out.begin(), out.end());
    return out;
}

QVector<CronJob> cronJobs(const QStringList &lines) {
    static const QRegularExpression variable("^\\w+\\s*="), ws("\\s+");
    QVector<CronJob> out;
    for (int i = 0; i < lines.size(); ++i) {
        const QString s = lines[i].trimmed();
        if (s.isEmpty() || s.startsWith('#') || variable.match(s).hasMatch()) continue;
        const int n = s.startsWith('@') ? 1 : 5;
        int pos = 0, fields = 0;
        QStringList sched;
        while (fields < n) {
            const auto m = ws.match(s, pos);
            if (!m.hasMatch()) break;
            sched << s.mid(pos, m.capturedStart() - pos);
            pos = m.capturedEnd();
            ++fields;
        }
        if (fields == n) out << CronJob{i, sched.join(' '), s.mid(pos)};
    }
    return out;
}

QString desktopQuote(const QString &in) {
    QString arg = in;
    arg.replace('%', "%%").replace('\n', ' ');
    static const QRegularExpression special("[\\s\"'\\\\><~|&;$*?#()`]");
    if (arg.isEmpty() || special.match(arg).hasMatch()) {
        QString quoted = "\"";
        for (const QChar c : arg) {
            if (QString("\"`$\\").contains(c)) quoted += '\\';
            quoted += c;
        }
        quoted += '"';
        arg = quoted.replace('\\', "\\\\");   // string-value escaping comes on top
    }
    return arg;
}

QMap<QString, QString> desktopEntry(const QString &text) {
    QMap<QString, QString> out;
    bool main = false;
    for (const QString &raw : text.split('\n')) {
        const QString line = raw.trimmed();
        if (line.startsWith('[')) main = line == "[Desktop Entry]";
        else if (main && line.contains('='))
            out.insert(line.section('=', 0, 0).trimmed(), line.section('=', 1).trimmed());
    }
    return out;
}

}
