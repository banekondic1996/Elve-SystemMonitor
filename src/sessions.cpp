// Disk I/O, Network and Users tabs.
#include "pages.h"

#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QDir>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QFile>
#include <QMenu>
#include <QStandardPaths>
#include <unistd.h>

DiskIoPage::DiskIoPage(Context &ctx) : Page(ctx, "Disk I/O") {
    box->addWidget(heading("Disk I/O by Process"));
    table_ = new Table({{"PID", "pid", {}, {}, {}}, {"Name", "name", {}, {}, "cmd"}, {"Read", "read", fmtRate, {}, {}},
                        {"Write", "write", fmtRate, {}, {}}, {"Total I/O", "total", fmtRate, {}, {}}},
                       "pid", 4, Qt::DescendingOrder, {90, 280, 130, 130});
    box->addWidget(table_);
    status_ = note();
    box->addWidget(status_);
}

void DiskIoPage::tick() {
    collect::Rows rows;
    for (QVariantMap r : ctx.processes.scan(true)) {
        const double total = r.value("read").toDouble() + r.value("write").toDouble();
        if (total > 1024) {
            r["total"] = total;
            rows << r;
        }
    }
    table_->setRows(rows);
    QString text = rows.isEmpty() ? "No significant disk I/O right now." : "";
    if (geteuid()) text += "  Other users' processes are hidden unless the app runs as root.";
    status_->setText(text.trimmed());
}

// ---------------------------------------------------------------- network
// $1: cgroup2 root, $2: app group, then the PIDs. Connections that are already open keep their old
// cgroup, so the rule does not touch them: they are closed with `ss -K` after the move.
static const char *BLOCK = R"(
root=$1; app=$1/no-internet/$2; shift 2
fail() { rmdir "$app" "$root/no-internet" 2>/dev/null; echo "Could not block: $1" >&2; exit 1; }
mkdir -p "$app" || fail "cgroup v2 is not available."
if command -v iptables >/dev/null 2>&1; then
    for t in iptables ip6tables; do
        $t -C OUTPUT ! -o lo -m cgroup --path no-internet -j DROP 2>/dev/null ||
        $t -I OUTPUT 1 ! -o lo -m cgroup --path no-internet -j DROP ||
        { [ $t = ip6tables ] && [ ! -e /proc/net/if_inet6 ]; } || fail "$t refused the rule."
    done
elif command -v nft >/dev/null 2>&1; then
    nft add table inet elve && nft 'add chain inet elve output { type filter hook output priority 0; }' &&
    nft flush chain inet elve output &&
    nft 'add rule inet elve output oifname != "lo" socket cgroupv2 level 1 "no-internet" drop' ||
        fail "nftables refused the rule."
else
    fail "neither iptables nor nft is installed."
fi
for p; do echo "$p" > "$app/cgroup.procs" 2>/dev/null; done
grep -q . "$app/cgroup.procs" || fail "none of the processes could be moved."
pids=$(cat "$app/cgroup.procs" | tr '\n' '|'); pids=${pids%|}
ss -tunpH 2>/dev/null | grep -E "pid=($pids)," | while read -r _ _ _ _ local peer _; do
    host=${peer%:*}; case $host in *%*) host=${host%%\%*}; case $peer in \[*) host="$host]";; esac;; esac
    [ "${peer##*:}" = "*" ] || ss -K -tu dst "$host" sport = ":${local##*:}" dport = ":${peer##*:}" >/dev/null 2>&1
done
exit 0
)";

// $1: cgroup2 root, $2: app group, $3: where to put unknown processes, then "pid:cgroup" pairs
static const char *UNBLOCK = R"(
root=$1; app=$1/no-internet/$2; fallback=$3; shift 3
for p in $(cat "$app/cgroup.procs"); do
    to=$fallback
    for pair; do [ "${pair%%:*}" = "$p" ] && to=${pair#*:}; done
    echo "$p" > "$root$to/cgroup.procs" 2>/dev/null || echo "$p" > "$root/cgroup.procs"
done
rmdir "$app" || exit 1
for d in "$root"/no-internet/*/; do [ -d "$d" ] && exit 0; done      # other apps stay blocked
for t in iptables ip6tables; do
    while $t -D OUTPUT ! -o lo -m cgroup --path no-internet -j DROP 2>/dev/null; do :; done
done
nft delete table inet elve 2>/dev/null
rmdir "$root/no-internet" 2>/dev/null
exit 0
)";

static QJsonObject savedBlocks() {
    QFile f(Settings::dir() + "/blocks.json");
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
}

static void saveBlocks(const QJsonObject &o) {
    QDir().mkpath(Settings::dir());
    QFile f(Settings::dir() + "/blocks.json");
    if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(o).toJson());
}

void NetworkPage::killConnection(const QVariantMap &row, std::function<void(const Result &)> done) {
    // only this app's sockets to this address, picked by both port numbers
    static const QString script =
        "for s; do l=${s% *}; r=${s#* }; h=${r%:*}; case $h in *%*) h=${h%%\\%*}; case $r in \\[*) h=\"$h]\";; esac;; esac; "
        "ss -HK -tu dst \"$h\" sport = \":${l##*:}\" dport = \":${r##*:}\"; done";
    ctx.runner.privileged(QStringList{"sh", "-c", script, "elve"} + row["sockets"].toStringList(), this,
                          [done](Result r) {
        if (!r.code && r.out.trimmed().isEmpty())
            r = {1, {}, r.err.trimmed().isEmpty() ? "Nothing was closed: the connection is already gone, or this "
                                                    "kernel cannot close sockets." : r.err};
        done(r);
    });
}

void NetworkPage::block(const QString &app, const QList<int> &pids, std::function<void(const Result &)> done) {
    const QString group = collect::blockName(app);
    QJsonObject all = savedBlocks(), entry = all[group].toObject(), from = entry["pids"].toObject();
    QStringList args{"sh", "-c", BLOCK, "elve", cgroupRoot, group};
    for (int pid : pids) {
        const QString cgroup = collect::cgroupOf(pid);
        if (cgroup.section('/', -1).startsWith("elve_"))       // moving it would silently lift the limit
            return done({1, {}, "This app has a CPU limit. Remove the limit first, then block it."});
        if (!cgroup.startsWith("/no-internet")) from[QString::number(pid)] = cgroup;
        args << QString::number(pid);
    }
    entry["app"] = app;
    entry["pids"] = from;
    all[group] = entry;
    saveBlocks(all);                                            // needed to undo it
    ctx.runner.privileged(args, this, [this, done](const Result &r) {
        updateBlocked();
        done(r);
    });
}

void NetworkPage::unblock(const QString &group, std::function<void(const Result &)> done) {
    const QJsonObject from = savedBlocks()[group].toObject()["pids"].toObject();
    // children started while blocked go where the rest of the app came from
    const QString fallback = from.isEmpty() ? QString("/") : from.begin().value().toString();
    QStringList args{"sh", "-c", UNBLOCK, "elve", cgroupRoot, group, fallback};
    for (auto it = from.begin(); it != from.end(); ++it) args << it.key() + ":" + it.value().toString();
    ctx.runner.privileged(args, this, [this, group, done](const Result &r) {
        if (!r.code) {
            QJsonObject all = savedBlocks();
            all.remove(group);
            saveBlocks(all);
        }
        updateBlocked();
        done(r);
    });
}

void NetworkPage::updateBlocked() {
    const int n = collect::blocks(cgroupRoot).size();
    blocked_->setVisible(n > 0);
    blocked_->setText(QString("⛔ Blocked apps (%1)").arg(n));
}

void NetworkPage::menu(const QVariantMap &row, const QPoint &pos) {
    const QString ip = row["ip"].toString(), app = row["app"].toString(), group = collect::blockName(app);
    QList<int> seeds;
    for (const QVariant &p : row["pids"].toList()) seeds << p.toInt();
    bool isBlocked = false;
    for (const auto &b : collect::blocks(cgroupRoot)) isBlocked |= b.name == group;

    QMenu m(this);
    m.addAction("Copy IP", this, [ip] { QGuiApplication::clipboard()->setText(ip); });
    m.addSeparator();
    m.addAction("Kill Connection", this, [this, row, ip, app] {
        if (!confirm(this, QString("Close the connections of %1 to %2?\n\nThe app may reconnect.").arg(app, ip))) return;
        killConnection(row, [this](const Result &r) { if (report(this, r, "Connection closed.")) tick(); });
    });
    if (isBlocked) {
        m.addAction("Unblock " + app, this, [this, group] {
            unblock(group, [this](const Result &r) { report(this, r, "Network access restored."); });
        });
    } else if (seeds.isEmpty()) {
        // without root, ss names only your own processes
        m.addAction("Block App (its process is not visible)")->setEnabled(false);
    } else {
        m.addAction(QString("Block Network for %1…").arg(app), this, [this, app, seeds] {
            const QList<int> pids = collect::appProcesses(seeds);
            if (pids.isEmpty() || !confirm(this, QString(
                    "Block all network access for %1 (%2 processes)?\n\nOpen connections are closed. The block "
                    "lasts until you unblock it or reboot. If you quit the app and start it again, the new "
                    "process is not blocked.").arg(app).arg(pids.size())))
                return;
            block(app, pids, [this, app](const Result &r) {
                if (report(this, r, "Network access blocked for " + app + ".")) tick();
            });
        });
    }
    m.exec(pos);
}

void NetworkPage::blockedDialog() {
    QDialog d(this);
    d.setWindowTitle("Blocked apps");
    d.resize(460, 240);
    auto *v = new QVBoxLayout(&d);
    const QJsonObject saved = savedBlocks();
    for (const auto &b : collect::blocks(cgroupRoot)) {
        auto *row = new QHBoxLayout;
        const QString app = saved[b.name].toObject()["app"].toString(b.name.mid(4));
        row->addWidget(new QLabel(b.pids.isEmpty() ? app + " — no longer running"
                                                   : QString("%1 — %2 processes").arg(app).arg(b.pids.size())), 1);
        auto *button = new QPushButton("Unblock");
        const QString name = b.name;
        connect(button, &QPushButton::clicked, &d, [this, &d, name] {
            d.accept();
            unblock(name, [this](const Result &r) { report(this, r, "Network access restored."); });
        });
        row->addWidget(button);
        v->addLayout(row);
    }
    v->addStretch();
    d.exec();
}

NetworkPage::NetworkPage(Context &ctx) : Page(ctx, "Network") {
    blocked_ = new QPushButton;
    blocked_->hide();
    connect(blocked_, &QPushButton::clicked, this, [this] { blockedDialog(); });
    box->addWidget(blocked_, 0, Qt::AlignRight);
    table = new Table({{"IP address", "ip", {}, {}, {}}, {"App", "app", {}, {}, {}}, {"Upload", "up", fmtRate, {}, {}},
                       {"Download", "down", fmtRate, {}, {}}}, "key", 3, Qt::DescendingOrder, {320, 220, 140});
    table->setToolTip("Upload/download is measured for TCP. UDP (including QUIC) shows “—”.");
    table->onMenu([this](const QVariantMap &row, const QPoint &pos) { menu(row, pos); });
    box->addWidget(table);
    status_ = note();
    status_->hide();
    box->addWidget(status_);
}

void NetworkPage::activate() {
    connections_.reset();
    tick();
}

void NetworkPage::tick() {
    updateBlocked();
    if (busy_) return;
    busy_ = true;
    ctx.runner.run({"ss", "-tuinpH"}, this, [this](const Result &r) {
        busy_ = false;
        status_->setVisible(r.code != 0);
        if (r.code) {
            status_->setText(r.code == 127 ? "The “ss” command is missing. Install the iproute2 package." : r.err);
            return;
        }
        table->setRows(connections_.update(r.out, QDateTime::currentMSecsSinceEpoch()));
    }, {}, 10);
}

// ---------------------------------------------------------------- users
UsersPage::UsersPage(Context &ctx) : Page(ctx, "Users") {
    box->addWidget(heading("Logged In Users"));
    table = new Table({{"User", "USER", {}, {}, {}}, {"TTY", "TTY", {}, {}, {}}, {"From", "FROM", {}, {}, {}},
                       {"Login", "LOGIN@", {}, {}, {}}, {"Idle", "IDLE", {}, {}, {}}, {"What", "WHAT", {}, {}, {}}},
                      "TTY", 0, Qt::AscendingOrder, {130, 90, 180, 90, 80});
    table->onMenu([this](const QVariantMap &row, const QPoint &pos) {
        const QString user = row["USER"].toString(), tty = row["TTY"].toString();
        QMenu m(this);
        QAction *kill = m.addAction("Kill", this, [this, user, tty] { this->kill(user, tty); });
        if (!collect::killableTty(tty)) {
            kill->setText("Kill (no terminal for this session)");
            kill->setEnabled(false);
        }
        m.exec(pos);
    });
    box->addWidget(table);
    status_ = note();
    box->addWidget(status_);
}

void UsersPage::activate() {
    ctx.runner.run({"w"}, this, [this](const Result &r) {
        show(r.code ? QString() : r.out);
        if (r.code) status_->setText(r.err.trimmed());
    });
}

void UsersPage::tick() {
    if (++ticks_ % 3 == 0) activate();
}

void UsersPage::show(const QString &out) {
    const auto rows = collect::parseW(out);
    table->setRows(rows);
    status_->setText(rows.isEmpty() ? "“w” reports no logged-in sessions." : "Right-click a session to kill it.");
}

// Terminals this app, or a parent of it, is attached to.
static QStringList ownTtys() {
    QStringList found;
    int pid = getpid();
    while (pid > 1) {
        found << QFile::symLinkTarget(QString("/proc/%1/fd/0").arg(pid)).remove("/dev/");
        const QString stat = collect::readFile(QString("/proc/%1/stat").arg(pid));
        pid = stat.mid(stat.lastIndexOf(')') + 2).section(' ', 1, 1).toInt();
    }
    return found;
}

void UsersPage::kill(const QString &user, const QString &tty) {
    const QString warning = ownTtys().contains(tty) ? "\n\nWARNING: this app is running from that terminal." : "";
    if (!confirm(this, QString("Kill the session of %1 on %2?\n\nsudo pkill -HUP -t %2%3").arg(user, tty, warning)))
        return;
    ctx.runner.privileged({"pkill", "-HUP", "-t", tty}, this, [this, tty](Result r) {
        if (r.code == 1 && r.err.isEmpty()) r.err = "No processes found on " + tty + ".";
        report(this, r, "Sent hang-up to " + tty + ".");
        activate();
    });
}
