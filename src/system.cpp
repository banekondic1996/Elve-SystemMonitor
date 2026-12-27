// Startup Apps, Cron Jobs and Services tabs.
#include "pages.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QIcon>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>
#include <QSet>
#include <QTabWidget>
#include <pwd.h>
#include <unistd.h>

static QString userDir() {
    const QString base = qEnvironmentVariable("XDG_CONFIG_HOME");
    return (base.isEmpty() ? QDir::homePath() + "/.config" : base) + "/autostart";
}
static const char *SYSTEM_DIR = "/etc/xdg/autostart";

static QString fileName(const QString &name) {
    QString n = name;
    n.replace(QRegularExpression("[^\\w.-]"), "_");
    return (n.isEmpty() ? "app" : n) + ".desktop";
}

// ---------------------------------------------------------------- startup
StartupPage::StartupPage(Context &ctx) : Page(ctx, "Startup Apps") {
    box->addWidget(heading("Startup Applications"));
    where_ = new QComboBox;
    where_->addItem("This user (~/.config/autostart)", userDir());
    where_->addItem("All users (/etc/xdg/autostart)", SYSTEM_DIR);
    connect(where_, &QComboBox::currentIndexChanged, this, [this] { activate(); });
    box->addWidget(where_);
    table = new Table({{"Name", "name", {}, {}, {}}, {"Command", "cmd", {}, {}, "path"}}, "path", 0,
                      Qt::AscendingOrder, {260});
    box->addWidget(table);
    box->addLayout(buttonRow({{"+ Add application", [this] { QDialog *d = addDialog(); d->exec(); d->deleteLater(); }},
                              {"Remove selected", [this] { remove(); }}, {"Refresh", [this] { activate(); }}}));
}

void StartupPage::activate() {
    collect::Rows rows;
    const QDir dir(where_->currentData().toString());
    for (const QString &f : dir.entryList({"*.desktop"}, QDir::Files)) {
        const auto e = collect::desktopEntry(collect::readFile(dir.filePath(f)));
        rows << QVariantMap{{"path", dir.filePath(f)}, {"name", e.value("Name", f)}, {"cmd", e.value("Exec", "Unknown")}};
    }
    table->setRows(rows);
}

QString StartupPage::entry(const QString &name, const QStringList &argv, bool terminal) {
    QStringList quoted;
    for (const QString &a : argv) quoted << collect::desktopQuote(a);
    return QString("[Desktop Entry]\nType=Application\nName=%1\nExec=%2\nTerminal=%3\nX-GNOME-Autostart-enabled=true\n")
        .arg(QString(name).replace('\n', ' '), quoted.join(' '), terminal ? "true" : "false");
}

static bool writeFile(const QString &path, const QString &content) {
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(content.toUtf8()) >= 0;
}

void StartupPage::addProcess(QWidget *parent, const QVariantMap &row) {
    const QString name = row["name"].toString();
    QDir().mkpath(userDir());
    if (writeFile(userDir() + "/" + fileName(name), entry(name, row["argv"].toStringList(), false)))
        QMessageBox::information(parent, "Done", "Added " + name + " to startup.");
    else
        QMessageBox::warning(parent, "Failed", "Could not write to " + userDir());
}

void StartupPage::save(const QString &name, const QString &content) {
    const QString dir = where_->currentData().toString(), path = dir + "/" + fileName(name);
    if (QFile::exists(path) && !confirm(this, name + " is already listed. Replace it?")) return;
    QDir().mkpath(dir);
    if (writeFile(path, content)) return activate();
    ctx.runner.privileged({"install", "-m", "644", "/dev/stdin", path}, this, [this](const Result &r) {
        if (r.code) ::report(this, r, "");
        activate();
    }, content.toUtf8());
}

collect::Rows StartupPage::installedApps() {
    collect::Rows rows;
    QSet<QString> seen;
    const QStringList dirs{QDir::homePath() + "/.local/share/applications", "/usr/local/share/applications",
                           "/usr/share/applications", "/var/lib/flatpak/exports/share/applications",
                           QDir::homePath() + "/.local/share/flatpak/exports/share/applications",
                           "/var/lib/snapd/desktop/applications"};
    for (const QString &d : dirs) {
        for (const QString &f : QDir(d).entryList({"*.desktop"}, QDir::Files | QDir::System)) {
            if (seen.contains(f)) continue;
            seen.insert(f);
            const QString content = collect::readFile(d + "/" + f);
            const auto e = collect::desktopEntry(content);
            if (e.value("Type") != "Application" || e.value("NoDisplay") == "true" || e.value("Hidden") == "true") continue;
            rows << QVariantMap{{"name", e.value("Name", f)}, {"exec", e.value("Exec")}, {"icon", e.value("Icon")},
                                {"content", content}};
        }
    }
    return rows;
}

QDialog *StartupPage::addDialog() {
    auto *d = new QDialog(this);
    d->setWindowTitle("Add startup application");
    d->resize(560, 480);
    auto *layout = new QVBoxLayout(d);
    auto *tabs = new QTabWidget;
    layout->addWidget(tabs);

    auto *installed = new QWidget;
    auto *v = new QVBoxLayout(installed);
    auto *search = new QLineEdit;
    search->setClearButtonEnabled(true);
    search->setPlaceholderText("Search installed applications…");
    auto *list = new QListWidget;
    list->setIconSize({24, 24});
    const auto apps = installedApps();
    for (const QVariantMap &a : apps) {
        const QString icon = a["icon"].toString();
        auto *item = new QListWidgetItem(icon.startsWith('/') ? QIcon(icon) : QIcon::fromTheme(icon), a["name"].toString());
        item->setToolTip(a["exec"].toString());
        item->setData(Qt::UserRole, a["content"]);
        list->addItem(item);
    }
    list->sortItems();
    connect(search, &QLineEdit::textChanged, list, [list](const QString &t) {
        for (int i = 0; i < list->count(); ++i)
            list->item(i)->setHidden(!list->item(i)->text().contains(t, Qt::CaseInsensitive));
    });
    v->addWidget(search);
    v->addWidget(list);
    tabs->addTab(installed, "Installed applications");

    auto *custom = new QWidget;
    auto *form = new QFormLayout(custom);
    auto *name = new QLineEdit;
    name->setObjectName("name");
    auto *command = new QLineEdit;
    command->setObjectName("command");
    command->setPlaceholderText("/usr/bin/program --option");
    auto *browse = new QPushButton("Browse…");
    connect(browse, &QPushButton::clicked, d, [d, command, name] {
        const QString path = QFileDialog::getOpenFileName(d, "Choose a program or script", QDir::homePath());
        if (path.isEmpty()) return;
        command->setText(path.contains(' ') ? "\"" + path + "\"" : path);
        if (name->text().isEmpty()) name->setText(QFileInfo(path).baseName());
    });
    auto *line = new QHBoxLayout;
    line->addWidget(command, 1);
    line->addWidget(browse);
    auto *terminal = new QCheckBox("Run in a terminal");
    form->addRow("Name:", name);
    form->addRow("Command:", line);
    form->addRow("", terminal);
    tabs->addTab(custom, "Custom command");

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText("Add");
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);
    connect(list, &QListWidget::itemDoubleClicked, buttons->button(QDialogButtonBox::Ok), &QPushButton::click);
    connect(buttons, &QDialogButtonBox::accepted, d, [=] {
        if (tabs->currentIndex() == 0) {
            auto *item = list->currentItem();
            if (!item || item->isHidden()) return;
            d->accept();
            save(item->text(), item->data(Qt::UserRole).toString());
        } else {
            const QStringList argv = QProcess::splitCommand(command->text());
            if (name->text().trimmed().isEmpty() || argv.isEmpty()) {
                QMessageBox::warning(d, "Missing", "Enter both a name and a command.");
                return;
            }
            d->accept();
            save(name->text().trimmed(), entry(name->text().trimmed(), argv, terminal->isChecked()));
        }
    });
    return d;
}

void StartupPage::remove() {
    const QVariantMap row = table->current();
    if (row.isEmpty() || !confirm(this, "Remove startup app “" + row["name"].toString() + "”?")) return;
    const QString path = row["path"].toString();
    if (QFile::remove(path)) return activate();
    ctx.runner.privileged({"rm", "--", path}, this, [this](const Result &r) {
        ::report(this, r, "Removed.");
        activate();
    });
}

// ---------------------------------------------------------------- cron
static QString me() {
    const passwd *pw = getpwuid(getuid());
    return pw ? QString::fromLocal8Bit(pw->pw_name) : QString();
}

static QStringList allUsers() {
    QStringList out;
    setpwent();
    while (const passwd *pw = getpwent()) out << QString::fromLocal8Bit(pw->pw_name);
    endpwent();
    out.sort();
    return out;
}

static void crontab(Runner &runner, QObject *owner, const QString &user, const QStringList &args, Done done,
                    const QByteArray &input = {}) {
    if (user == me()) runner.run(QStringList{"crontab"} + args, owner, done, input);
    else runner.privileged(QStringList{"crontab", "-u", user} + args, owner, done, input);
}

// An absent crontab is empty; any other failure must not be, or a later write would wipe it.
static void readCron(Runner &runner, QObject *owner, const QString &user,
                     std::function<void(bool ok, const QStringList &, const QString &)> done) {
    crontab(runner, owner, user, {"-l"}, [done](const Result &r) {
        if (r.code == 0) {
            QStringList lines = r.out.split('\n');
            if (!lines.isEmpty() && lines.last().isEmpty()) lines.removeLast();
            done(true, lines, {});
        } else if (r.err.contains("no crontab for")) {
            done(true, {}, {});
        } else {
            done(false, {}, r.err.trimmed());
        }
    });
}

static QByteArray cronText(const QStringList &lines) {
    return lines.isEmpty() ? QByteArray("\n") : (lines.join('\n') + '\n').toUtf8();
}

void CronPage::scheduleDialog(QWidget *parent, Runner &runner, const QVariantMap &row) {
    QDialog d(parent);
    d.setWindowTitle("Schedule Task");
    d.resize(520, 0);
    auto *form = new QFormLayout(&d);
    auto *who = new QComboBox;
    who->addItems(allUsers());
    who->setCurrentText(me());
    form->addRow("User to run as:", who);
    QStringList quoted;
    for (const QString &a : row["argv"].toStringList()) {
        static const QRegularExpression safe("^[\\w@%+=:,./-]+$");
        quoted << (safe.match(a).hasMatch() ? a : "'" + QString(a).replace("'", "'\\''") + "'");
    }
    auto *command = new QLineEdit(quoted.join(' ').replace('%', "\\%"));
    form->addRow("Command:", command);
    QList<QLineEdit *> fields;
    for (const char *label : {"Minute (0-59)", "Hour (0-23)", "Day of month (1-31)", "Month (1-12)", "Day of week (0-6)"}) {
        auto *e = new QLineEdit("*");
        form->addRow(QString(label) + ":", e);
        fields << e;
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    form->addRow(buttons);
    if (d.exec() != QDialog::Accepted) return;
    static const QRegularExpression valid("^[0-9A-Za-z*,/-]+$");
    QStringList parts;
    for (QLineEdit *e : fields) {
        const QString v = e->text().trimmed().isEmpty() ? "*" : e->text().trimmed();
        if (!valid.match(v).hasMatch()) {
            QMessageBox::warning(parent, "Invalid", "Check the schedule fields.");
            return;
        }
        parts << v;
    }
    const QString cmd = command->text().simplified().isEmpty() ? QString() : command->text().replace('\n', ' ');
    if (cmd.isEmpty()) return;
    const QString line = parts.join(' ') + " " + cmd, user = who->currentText();
    readCron(runner, parent, user, [parent, &runner, user, line](bool ok, const QStringList &lines, const QString &err) {
        if (!ok) {
            ::report(parent, {1, {}, err}, {});
            return;
        }
        crontab(runner, parent, user, {"-"}, [parent, user, line](const Result &r) {
            ::report(parent, r, "Scheduled for " + user + ":\n\n" + line);
        }, cronText(lines + QStringList{line}));
    });
}

CronPage::CronPage(Context &ctx) : Page(ctx, "Cron Jobs") {
    box->addWidget(heading("Cron Jobs"));
    user_ = new QComboBox;
    user_->addItems(allUsers());
    user_->setCurrentText(me());
    connect(user_, &QComboBox::activated, this, [this] { activate(); });
    box->addWidget(user_);
    table = new Table({{"Schedule", "schedule", {}, {}, {}}, {"Command", "cmd", {}, {}, "cmd"}}, "index", 0,
                      Qt::AscendingOrder, {180});
    box->addWidget(table);
    status_ = note();
    box->addWidget(status_);
    box->addLayout(buttonRow({{"Remove selected", [this] { removeSelected(); }}, {"Refresh", [this] { activate(); }}}));
}

void CronPage::activate() {
    const QString user = user_->currentText();
    readCron(ctx.runner, this, user, [this, user](bool, const QStringList &lines, const QString &err) {
        if (user != user_->currentText()) return;
        lines_ = lines;
        collect::Rows rows;
        for (const auto &j : collect::cronJobs(lines))
            rows << QVariantMap{{"index", j.line}, {"schedule", j.schedule}, {"cmd", j.command}};
        table->setRows(rows);
        status_->setText(!err.isEmpty() ? err : rows.isEmpty() ? "No cron jobs." : "");
    });
}

void CronPage::removeSelected(bool ask) {
    const QVariantMap row = table->current();
    const QString user = user_->currentText();
    if (row.isEmpty()) return;
    if (ask && !confirm(this, "Remove cron job?\n\n" + row["schedule"].toString() + " " + row["cmd"].toString())) return;
    const QString target = lines_.value(row["index"].toInt());
    readCron(ctx.runner, this, user, [this, user, target, ask](bool ok, QStringList lines, const QString &err) {
        if (!ok || !lines.removeOne(target)) {
            ::report(this, {1, {}, err.isEmpty() ? "The crontab changed; refresh and try again." : err}, {});
            return;
        }
        crontab(ctx.runner, this, user, {"-"}, [this, ask](const Result &r) {
            if (ask) ::report(this, r, "Removed.");
            activate();
        }, cronText(lines));
    });
}

// ---------------------------------------------------------------- services
// green: working, red: broken, orange: in between, grey: off
static QColor statusColor(const QVariant &v) {
    const QString s = v.toString();
    const bool dark = theme::isDark();
    if (s == "active" || s == "running" || s == "listening" || s == "enabled")
        return QColor(dark ? "#3ddc84" : "#137a3f");
    if (s == "failed" || s == "masked" || s == "bad") return QColor(dark ? "#ff5c5c" : "#c62828");
    if (s == "activating" || s == "deactivating" || s == "reloading" || s == "auto-restart")
        return QColor(dark ? "#ffb02e" : "#a35c00");
    return theme::muted();
}

ServicesPage::ServicesPage(Context &ctx) : Page(ctx, "Services") {
    box->addWidget(heading("System Services"));
    auto *bar = new QHBoxLayout;
    search_ = new QLineEdit;
    search_->setPlaceholderText("Search services…");
    search_->setClearButtonEnabled(true);
    filter_ = new QComboBox;
    filter_->addItems({"All Services", "Running Only", "Enabled Only", "Disabled Only"});
    bar->addWidget(search_, 1);
    bar->addWidget(filter_);
    box->addLayout(bar);
    table_ = new Table({{"Service", "name", {}, {}, {}}, {"Active", "active", {}, {}, {}, statusColor},
                        {"Sub", "sub", {}, {}, {}, statusColor},
                        {"Boot", "boot", {}, {}, {}, statusColor}, {"Description", "description", {}, {}, {}}},
                       "name", 0, Qt::AscendingOrder, {280, 90, 90, 90});
    connect(search_, &QLineEdit::textChanged, this, [this](const QString &t) { table_->filter(t); });
    connect(filter_, &QComboBox::currentIndexChanged, this, [this] { apply(); });
    table_->onMenu([this](const QVariantMap &, const QPoint &pos) {
        QMenu m(this);
        for (const QString verb : {"start", "stop", "restart", "enable", "disable"})
            m.addAction(verb.left(1).toUpper() + verb.mid(1), this, [this, verb] { action(verb); });
        m.exec(pos);
    });
    box->addWidget(table_);
    status_ = note();
    box->addWidget(status_);
    box->addLayout(buttonRow({{"Start", [this] { action("start"); }}, {"Stop", [this] { action("stop"); }},
                              {"Restart", [this] { action("restart"); }}, {"Enable", [this] { action("enable"); }},
                              {"Disable", [this] { action("disable"); }}, {"Refresh", [this] { activate(); }}}));
}

void ServicesPage::activate() {
    ctx.runner.run({"systemctl", "list-units", "--type=service", "--all", "--no-pager", "--plain", "--no-legend"}, this,
                   [this](const Result &units) {
        if (units.code) {
            status_->setText("Failed to load services: " + units.err.trimmed());
            return;
        }
        const QString out = units.out;
        ctx.runner.run({"systemctl", "list-unit-files", "--type=service", "--no-pager", "--no-legend"}, this,
                       [this, out](const Result &files) { loaded(out, files.out); });
    });
}

void ServicesPage::loaded(const QString &units, const QString &files) {
    QMap<QString, QVariantMap> map;
    for (const QString &line : units.split('\n')) {
        const QString s = line.simplified();
        const QString name = s.section(' ', 0, 0);
        if (name.endsWith(".service"))
            map[name] = {{"name", name}, {"active", s.section(' ', 2, 2)}, {"sub", s.section(' ', 3, 3)},
                         {"boot", ""}, {"description", s.section(' ', 4)}};
    }
    for (const QString &line : files.split('\n')) {
        const QString s = line.simplified(), name = s.section(' ', 0, 0), boot = s.section(' ', 1, 1);
        if (boot.isEmpty() || name.endsWith("@.service")) continue;
        if (!map.contains(name))
            map[name] = {{"name", name}, {"active", "inactive"}, {"sub", "dead"}, {"description", ""}};
        map[name]["boot"] = boot;
    }
    rows_.clear();
    for (const QVariantMap &r : map) rows_ << r;
    status_->clear();
    apply();
}

void ServicesPage::apply() {
    const int f = filter_->currentIndex();
    collect::Rows rows;
    for (const QVariantMap &r : rows_)
        if (f == 0 || (f == 1 && r["active"] == "active") || (f == 2 && r["boot"] == "enabled")
            || (f == 3 && r["boot"] == "disabled"))
            rows << r;
    table_->setRows(rows);
}

void ServicesPage::action(const QString &verb) {
    const QString name = table_->current().value("name").toString();
    if (name.isEmpty() || !confirm(this, verb + " " + name + "?")) return;
    ctx.runner.privileged({"systemctl", verb, "--", name}, this, [this, verb, name](const Result &r) {
        ::report(this, r, verb + ": " + name + " done.");
        activate();
    });
}
