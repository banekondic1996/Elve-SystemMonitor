#include "pages.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDesktopServices>
#include <QDialog>
#include <QFileInfo>
#include <QUrl>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <algorithm>
#include <signal.h>
#include <unistd.h>

Page::Page(Context &ctx, const QString &title) : title(title), ctx(ctx), box(new QVBoxLayout(this)) {
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(10);
}

void textDialog(QWidget *parent, const QString &title, const QString &text) {
    QDialog d(parent);
    d.setWindowTitle(title);
    d.resize(720, 440);
    auto *layout = new QVBoxLayout(&d);
    auto *view = new QPlainTextEdit(text);
    view->setReadOnly(true);
    layout->addWidget(view);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    layout->addWidget(buttons);
    d.exec();
}

QHBoxLayout *buttonRow(const QVector<QPair<QString, std::function<void()>>> &buttons) {
    auto *row = new QHBoxLayout;
    for (const auto &b : buttons) {
        auto *button = new QPushButton(b.first);
        const auto f = b.second;
        QObject::connect(button, &QPushButton::clicked, button, [f] { f(); });
        row->addWidget(button);
    }
    row->addStretch();
    return row;
}

static QColor heat(double v, double a, double b, double c) {
    if (v >= c) return QColor(197, 42, 42, 128);
    if (v >= b) return QColor(214, 157, 133, 75);
    if (v >= a) return QColor(255, 160, 159, 25);
    return QColor(78, 201, 176, 22);
}

// ---------------------------------------------------------------- CPU limits
static QString stateFile() { return Settings::dir() + "/limits.json"; }

static QJsonObject originalGroups() {
    QFile f(stateFile());
    return f.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(f.readAll()).object() : QJsonObject();
}

static void remember(const QJsonObject &o) {
    QDir().mkpath(Settings::dir());
    QFile f(stateFile());
    if (f.open(QIODevice::WriteOnly)) f.write(QJsonDocument(o).toJson());
}

void ProcessesPage::applyLimit(int pid, int percent, std::function<void(const Result &)> done) {
    const QString current = collect::cgroupOf(pid);
    if (current.startsWith("/no-internet"))
        return done({1, {}, "This process is blocked from the network. Unblock it on the Network tab first."});
    QString group = current.section('/', -1);
    if (!group.startsWith("elve_")) {       // keep where it came from, to be able to undo
        group = "elve_" + QString::number(pid);
        QJsonObject o = originalGroups();
        o[group] = current;
        remember(o);
    }
    static const QString script =
        "echo +cpu > \"$1/cgroup.subtree_control\"; mkdir -p \"$1/$2\" && "
        "echo \"$3 100000\" > \"$1/$2/cpu.max\" && echo \"$4\" > \"$1/$2/cgroup.procs\" || "
        "{ rmdir \"$1/$2\" 2>/dev/null; echo 'Could not apply the limit. It needs cgroup v2 with the cpu controller.' >&2; exit 1; }";
    ctx.runner.privileged({"sh", "-c", script, "elve", ctx.cgroupRoot, group,
                           QString::number(percent * 1000), QString::number(pid)}, this, done);
}

void ProcessesPage::removeLimit(const QString &group, std::function<void(const Result &)> done) {
    const QString original = originalGroups().value(group).toString();
    // move everything (children too) back, fall back to the root group, then delete ours
    static const QString script =
        "for p in $(cat \"$1/$2/cgroup.procs\"); do "
        "echo $p > \"$1$3/cgroup.procs\" 2>/dev/null || echo $p > \"$1/cgroup.procs\" 2>/dev/null; done; "
        "rmdir \"$1/$2\"";
    ctx.runner.privileged({"sh", "-c", script, "elve", ctx.cgroupRoot, group, original}, this,
                          [group, done](const Result &r) {
        if (!r.code) {
            QJsonObject o = originalGroups();
            o.remove(group);
            remember(o);
        }
        done(r);
    });
}

// ---------------------------------------------------------------- page
ProcessesPage::ProcessesPage(Context &ctx) : Page(ctx, "Processes") {
    auto *top = new QHBoxLayout;
    search_ = new QLineEdit;
    search_->setPlaceholderText("Search by name, PID or user…");
    search_->setClearButtonEnabled(true);
    connect(search_, &QLineEdit::textChanged, this, [this](const QString &t) { table->filter(t); });
    top->addWidget(search_, 1);
    limited_ = new QPushButton;
    limited_->hide();
    connect(limited_, &QPushButton::clicked, this, [this] { limitsDialog(); });
    top->addWidget(limited_);
    killButton = new QPushButton("Kill Selected Process");
    killButton->setObjectName("danger");
    killButton->setEnabled(false);
    killButton->ensurePolished();
    killButton->setMinimumWidth(killButton->sizeHint().width());     // the label changes, the width does not
    connect(killButton, &QPushButton::clicked, this, [this] { killSelected(); });
    top->addWidget(killButton);
    box->addLayout(top);
    build();
}

void ProcessesPage::build() {      // recreate the table when the optional columns change
    const int layout = ctx.settings.showProcessDiskIO * 2 + ctx.settings.showProcessGPU;
    if (layout == layout_) return;
    layout_ = layout;
    const double total = double(collect::memInfo().value("MemTotal", 1));
    QVector<Column> cols{{"PID", "pid", {}, {}, {}}, {"Name", "name", {}, {}, "cmd"},
        {"CPU %", "cpu", fmtPercent, [](const QVariant &v) { return heat(v.toDouble(), 25, 50, 75); }, {}},
        {"Memory", "mem", [](const QVariant &v) { return fmtBytes(v.toDouble()); },
         [total](const QVariant &v) { return heat(v.toDouble() / total * 100, 1, 5, 10); }, {}},
        {"CPU limit", "limit", [](const QVariant &v) { return v.toInt() ? QString("⏱ %1%").arg(v.toInt()) : QString(); },
         [](const QVariant &v) { QColor c = theme::accent(); c.setAlpha(v.toInt() ? 90 : 0); return c; }, {}}};
    QVector<int> widths{70, 230, 80, 100, 90};
    if (ctx.settings.showProcessDiskIO) {
        cols << Column{"Disk Read", "read", fmtRate, {}, {}} << Column{"Disk Write", "write", fmtRate, {}, {}};
        widths << 100 << 100;
    }
    if (ctx.settings.showProcessGPU) {
        cols << Column{"GPU %", "gpu", fmtPercent, [](const QVariant &v) { return heat(v.toDouble(), 25, 50, 75); }, {}}
             << Column{"VRAM", "vram", [](const QVariant &v) { return fmtBytes(v.toDouble()); }, {}, {}};
        widths << 70 << 90;
    }
    cols << Column{"Threads", "threads", {}, {}, {}} << Column{"User", "user", {}, {}, {}};
    widths << 80 << 90;
    delete table;
    table = new Table(cols, "pid", 2, Qt::DescendingOrder, widths);
    table->setSelectionMode(QAbstractItemView::ExtendedSelection);     // Ctrl and Shift pick several
    table->setColumnHidden(4, true);          // "CPU limit", shown once a process has one
    table->filter(search_->text());
    table->onSelection([this] {
        const int n = table->selected().size();
        killButton->setEnabled(n > 0);
        killButton->setText(n > 1 ? QString("Kill %1 Processes").arg(n) : QString("Kill Selected Process"));
    });
    table->onMenu([this](const QVariantMap &row, const QPoint &pos) { menu(row, pos); });
    box->addWidget(table);
}

void ProcessesPage::activate() {
    build();
    tick();
}

void ProcessesPage::tick() {
    collect::Rows rows = ctx.processes.scan(ctx.settings.showProcessDiskIO);
    QHash<int, int> limit;
    const auto all = collect::limits(ctx.cgroupRoot);
    for (const auto &l : all)
        for (int pid : l.pids) limit[pid] = l.percent;
    const auto gpu = ctx.settings.showProcessGPU ? ctx.gpuPerProcess() : QHash<int, collect::GpuUse>();
    for (QVariantMap &r : rows) {
        const int pid = r["pid"].toInt();
        r["limit"] = limit.value(pid, 0);
        if (ctx.settings.showProcessGPU) {
            r["gpu"] = gpu.value(pid).gpu;
            r["vram"] = gpu.value(pid).vram;
        }
    }
    limited_->setVisible(!all.isEmpty());
    limited_->setText(QString("⏱ CPU limits (%1)").arg(all.size()));
    table->setRows(rows);
    const bool anyLimit = std::any_of(rows.begin(), rows.end(), [](const QVariantMap &r) { return r["limit"].toInt() > 0; });
    if (table->isColumnHidden(4) == anyLimit) {
        table->setColumnHidden(4, !anyLimit);
        if (anyLimit) table->setColumnWidth(4, 90);
    }
}

void ProcessesPage::menu(const QVariantMap &row, const QPoint &pos) {
    const int pid = row["pid"].toInt();
    const QStringList argv = row["argv"].toStringList();
    QString group = collect::cgroupOf(pid).section('/', -1);
    if (!group.startsWith("elve_")) group.clear();
    QMenu m(this);
    const collect::Rows chosen = table->selected();
    if (chosen.size() > 1) {            // the other entries only make sense for one process
        m.addAction(QString("Kill %1 Processes").arg(chosen.size()), this, [this, chosen] { kill(chosen); });
        m.exec(pos);
        return;
    }
    m.addAction("Kill Process", this, [this, row] { kill(collect::Rows{row}); });
    m.addSeparator();
    m.addAction(group.isEmpty() ? "Limit CPU…" : "Change CPU Limit…", this, [this, row] { limitDialog(row); });
    if (!group.isEmpty())
        m.addAction(QString("Remove CPU Limit (%1%)").arg(row["limit"].toInt()), this, [this, group] {
            removeLimit(group, [this](const Result &r) { if (report(this, r, "CPU limit removed.")) tick(); });
        });
    m.addAction("Schedule Task", this, [this, row] { CronPage::scheduleDialog(this, ctx.runner, row); })
        ->setEnabled(!argv.isEmpty());
    m.addAction("Add to Startup", this, [this, row] { StartupPage::addProcess(this, row); })->setEnabled(!argv.isEmpty());
    m.addSeparator();
    const auto lsof = [this, pid](const QStringList &args, const QString &what) {
        ctx.runner.run(QStringList{"lsof"} + args, this, [this, pid, what](const Result &r) {
            QStringList out;
            for (const QString &l : r.out.split('\n').mid(1))
                if (!l.isEmpty()) out << l.simplified().section(' ', 8);
            textDialog(this, QString("%1 - PID %2").arg(what).arg(pid),
                       out.isEmpty() ? (r.code == 127 ? r.err : "Nothing found (or no permission).") : out.join('\n'));
        });
    };
    m.addAction("View Open Files", this, [lsof, pid] { lsof({"-p", QString::number(pid)}, "Open files"); });
    m.addAction("View Connections", this, [lsof, pid] { lsof({"-i", "-a", "-p", QString::number(pid)}, "Connections"); });
    m.addAction("Open File Location", this, [this, row] { openLocation(row); });
    m.addAction("Details", this, [this, row] {
        textDialog(this, "Details - PID " + row["pid"].toString(),
                   QString("PID: %1\nName: %2\nUser: %3\nState: %4\nThreads: %5\nCPU: %6\nMemory: %7\n\nCommand:\n%8")
                       .arg(row["pid"].toString(), row["name"].toString(), row["user"].toString(), row["state"].toString(),
                            row["threads"].toString(), fmtPercent(row["cpu"]), fmtBytes(row["mem"].toDouble()),
                            row["cmd"].toString()));
    });
    m.exec(pos);
}

// Shows the program file in the file manager, or at least opens its folder.
static void reveal(QWidget *parent, QString path) {
    path = path.trimmed();
    if (path.endsWith(" (deleted)")) path.chop(10);
    const QFileInfo file(path);
    if (path.isEmpty() || !file.dir().exists()) {
        QMessageBox::warning(parent, "Open File Location", "The program file is not available.");
        return;
    }
    QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1",
                                                    "org.freedesktop.FileManager1", "ShowItems");
    m << QStringList{QUrl::fromLocalFile(path).toString()} << QString();
    if (QDBusConnection::sessionBus().call(m, QDBus::Block, 3000).type() == QDBusMessage::ReplyMessage) return;
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.absolutePath())))
        QMessageBox::information(parent, "File location", path);
}

void ProcessesPage::openLocation(const QVariantMap &row) {
    const QString link = QString("/proc/%1/exe").arg(row["pid"].toInt());
    const QString path = QFile::symLinkTarget(link);
    if (!path.isEmpty()) return reveal(this, path);
    if (row["argv"].toStringList().isEmpty()) {
        QMessageBox::information(this, "Open File Location", "This is a kernel thread; it has no program file.");
        return;
    }
    // another user's process: only root may read the link
    ctx.runner.privileged({"readlink", link}, this, [this](const Result &r) {
        if (!r.code) reveal(this, r.out);
        else if (r.err != "Cancelled") reveal(this, {});
    });
}

void ProcessesPage::killSelected() {
    const collect::Rows rows = table->selected();
    if (!rows.isEmpty()) kill(rows);
}

void ProcessesPage::kill(const collect::Rows &rows) {
    QStringList names;
    bool self = false;
    for (const QVariantMap &r : rows) {
        names << QString("%1 (%2)").arg(r["name"].toString(), r["pid"].toString());
        self |= r["pid"].toInt() == getpid();
    }
    const int more = names.size() - 12;
    if (more > 0) names = names.mid(0, 12) << QString("and %1 more").arg(more);
    const QString question = rows.size() == 1
        ? QString("Kill process %1?").arg(names.first())
        : QString("Kill these %1 processes?\n\n%2").arg(rows.size()).arg(names.join('\n'));
    if (!confirm(this, question + (self ? "\n\nThis includes the monitor itself." : ""))) return;

    QStringList denied, failed;                 // other users' processes need root, asked for once
    for (const QVariantMap &r : rows) {
        const int pid = r["pid"].toInt();
        if (pid == getpid() || ::kill(pid, SIGKILL) == 0 || errno == ESRCH) continue;
        if (errno == EPERM) denied << QString::number(pid);
        else failed << QString("%1: %2").arg(pid).arg(strerror(errno));
    }
    if (!failed.isEmpty()) QMessageBox::warning(this, "Failed", failed.join('\n'));
    const auto finish = [this, self] {
        if (self) ::kill(getpid(), SIGKILL);        // last, so the others are not left behind
        tick();
    };
    if (denied.isEmpty()) return finish();
    ctx.runner.privileged(QStringList{"kill", "-9"} + denied, this, [this, denied, finish](const Result &r) {
        report(this, r, denied.size() == 1 ? QString("Process %1 terminated.").arg(denied.first())
                                           : QString("%1 processes terminated.").arg(denied.size()));
        finish();
    });
}

void ProcessesPage::limitDialog(const QVariantMap &row) {
    const int pid = row["pid"].toInt();
    QDialog d(this);
    d.setWindowTitle(QString("Limit CPU - %1 (PID %2)").arg(row["name"].toString()).arg(pid));
    auto *form = new QFormLayout(&d);
    auto *spin = new QSpinBox;
    spin->setRange(1, 100 * ctx.cpu.logical);
    spin->setValue(row["limit"].toInt() ? row["limit"].toInt() : 50);
    spin->setSuffix(" %");
    form->addRow("CPU limit (100% = one core):", spin);
    form->addRow(note("Uses cgroup v2 and requires root. Limited processes are marked in the list."));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    form->addRow(buttons);
    if (d.exec() != QDialog::Accepted) return;
    applyLimit(pid, spin->value(), [this](const Result &r) { if (report(this, r, "CPU limit applied.")) tick(); });
}

void ProcessesPage::limitsDialog() {
    QDialog d(this);
    d.setWindowTitle("CPU limits");
    d.resize(620, 320);
    auto *layout = new QVBoxLayout(&d);
    auto *t = new Table({{"Process", "name", {}, {}, {}}, {"PIDs", "pids", {}, {}, {}},
                         {"Limit", "percent", [](const QVariant &v) { return v.toString() + "%"; }, {}, {}}},
                        "group", 0, Qt::AscendingOrder, {260, 220});
    layout->addWidget(t);
    const auto load = [this, t] {
        collect::Rows rows;
        for (const auto &l : collect::limits(ctx.cgroupRoot)) {
            QStringList ids;
            for (int p : l.pids) ids << QString::number(p);
            const QString name = l.pids.isEmpty() ? "(process has exited)"
                : collect::readFile(QString("/proc/%1/comm").arg(l.pids.first())).trimmed();
            rows << QVariantMap{{"group", l.group}, {"name", name}, {"pids", ids.join(", ")}, {"percent", l.percent}};
        }
        t->setRows(rows);
    };
    load();
    layout->addLayout(buttonRow({{"Remove limit", [this, t, load, &d] {
        const QString group = t->current().value("group").toString();
        if (group.isEmpty()) return;
        removeLimit(group, [this, load, &d](const Result &r) {
            if (report(&d, r, "CPU limit removed.")) {
                load();
                tick();
            }
        });
    }}, {"Close", [&d] { d.accept(); }}}));
    d.exec();
}
