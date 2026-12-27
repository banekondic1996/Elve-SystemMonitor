// Disk I/O, Network and Users tabs.
#include "pages.h"

#include <QDateTime>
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

NetworkPage::NetworkPage(Context &ctx) : Page(ctx, "Network") {
    table = new Table({{"IP address", "ip", {}, {}, {}}, {"App", "app", {}, {}, {}}, {"Upload", "up", fmtRate, {}, {}},
                       {"Download", "down", fmtRate, {}, {}}}, "key", 3, Qt::DescendingOrder, {320, 220, 140});
    table->setToolTip("Upload/download is measured for TCP. UDP (including QUIC) shows “—”.");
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
