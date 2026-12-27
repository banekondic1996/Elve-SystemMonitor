// System Logs, System Info and Settings tabs.
#include "pages.h"

#include <QCheckBox>
#include <QClipboard>
#include <QColorDialog>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHostInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QNetworkInterface>
#include <QPlainTextEdit>
#include <QProcess>
#include <QScrollArea>
#include <QSlider>
#include <QSplitter>
#include <QStorageInfo>
#include <QSysInfo>
#include <QApplication>

static QString field(const QJsonObject &e, const QString &key) {
    const QJsonValue v = e.value(key);
    if (v.isArray()) {       // journald sends non-UTF-8 text as a byte array
        QByteArray bytes;
        for (const QJsonValue &b : v.toArray()) bytes.append(char(b.toInt()));
        return QString::fromUtf8(bytes);
    }
    return v.toString();
}

LogsPage::LogsPage(Context &ctx) : Page(ctx, "System Logs") {
    box->addWidget(heading("System Logs"));
    auto *bar = new QHBoxLayout;
    auto *search = new QLineEdit;
    search->setPlaceholderText("Filter logs…");
    search->setClearButtonEnabled(true);
    auto *refresh = new QPushButton("Refresh");
    connect(refresh, &QPushButton::clicked, this, [this] { fillSources(); read(true); });
    source = new QComboBox;
    source->setMinimumWidth(240);
    source->addItem("System journal", QString());
    connect(source, &QComboBox::activated, this, [this] { read(true); });
    bar->addWidget(search, 1);
    bar->addWidget(refresh);
    bar->addWidget(source);
    box->addLayout(bar);
    // the first, hidden column is the position in the log, which keeps newest on top
    table = new Table({{"#", "seq", {}, {}, {}}, {"Time", "time", {}, {}, {}}, {"App", "app", {}, {}, {},
                       [](const QVariant &) { return QColor(theme::isDark() ? "#00e0a4" : "#007a5a"); }},
                       {"Message", "msg", {}, {}, {}}}, "cursor", 0, Qt::DescendingOrder, {0, 145, 130});
    table->setColumnHidden(0, true);
    connect(search, &QLineEdit::textChanged, this, [this](const QString &t) { table->filter(t); });
    details_ = new QPlainTextEdit;
    details_->setReadOnly(true);
    details_->setPlaceholderText("Select a log entry to open it here.");
    split = new QSplitter;            // list left, entry right, drag to resize
    split->addWidget(table);
    split->addWidget(details_);
    split->setChildrenCollapsible(false);
    split->setSizes(ctx.settings.logSplit);
    connect(split, &QSplitter::splitterMoved, this, [this] { this->ctx.settings.logSplit = split->sizes(); });
    table->onSelection([this] { open(); });
    box->addWidget(split, 1);
    status_ = note();
    box->addWidget(status_);
}

void LogsPage::fillSources() {
    const QString chosen = source->currentData().toString();
    source->clear();
    source->addItem("System journal", QString());
    for (const QString &path : collect::logFiles())
        source->addItem(path.mid(9) + (QFileInfo(path).isReadable() ? "" : "  (needs password)"), path);
    source->setCurrentIndex(qMax(0, source->findData(chosen)));
}

void LogsPage::activate() {
    fillSources();
    read(false);     // never pop up a password prompt just because the tab was shown
}

void LogsPage::read(bool mayAskPassword) {
    const QString path = source->currentData().toString();
    const bool readable = path.isEmpty() || QFileInfo(path).isReadable();
    if (!readable && !mayAskPassword) return;
    table->setRows({});
    details_->clear();
    status_->setText("Loading…");
    const auto done = [this, path](const Result &r) {
        if (path != source->currentData().toString()) return;       // another log was picked meanwhile
        if (path.isEmpty()) load(r.out);
        else loadLines(r.out, path);
        if (table->rows().isEmpty())
            status_->setText(!r.err.trimmed().isEmpty() ? r.err.trimmed()
                             : path.isEmpty() ? "No logs found. Root or the “adm” group may be needed." : "This log is empty.");
    };
    if (path.isEmpty()) {
        ctx.runner.run({"journalctl", "-n", "500", "--no-pager", "-o", "json"}, this, done);
        return;
    }
    const QString name = QFileInfo(path).fileName();
    QString reader = "tail -n 1000 -- \"$1\"";
    if (name.startsWith("wtmp") || name.startsWith("btmp")) reader = "last -n 1000 -f \"$1\"";
    else if (name.endsWith(".gz")) reader = "zcat -- \"$1\" | tail -n 1000";
    else if (name.endsWith(".xz")) reader = "xzcat -- \"$1\" | tail -n 1000";
    const QStringList argv{"sh", "-c", reader, "elve", path};
    if (readable) ctx.runner.run(argv, this, done);
    else ctx.runner.privileged(argv, this, done);
}

void LogsPage::loadLines(const QString &text, const QString &path) {
    collect::Rows rows;
    const QString name = QFileInfo(path).fileName();
    for (const QString &line : text.split('\n', Qt::SkipEmptyParts)) {
        QVariantMap row = collect::parseLogLine(line, name);
        row["seq"] = rows.size();
        row["cursor"] = path + ":" + QString::number(rows.size());
        row["entry"] = QVariantMap{{"MESSAGE", line}, {"FILE", path}};
        rows << row;
    }
    table->setRows(rows);
    status_->clear();
}

void LogsPage::load(const QString &json) {
    collect::Rows rows;
    const QStringList lines = json.split('\n', Qt::SkipEmptyParts);
    for (const QString &line : lines) {
        const QJsonObject e = QJsonDocument::fromJson(line.toUtf8()).object();
        if (e.isEmpty()) continue;
        QString app = field(e, "SYSLOG_IDENTIFIER");
        if (app.isEmpty()) app = field(e, "_COMM");
        const QString cursor = e.contains("__CURSOR") ? field(e, "__CURSOR") : line;
        rows << QVariantMap{{"seq", rows.size()}, {"cursor", cursor}, {"app", app.isEmpty() ? "unknown" : app},
                            {"time", QDateTime::fromMSecsSinceEpoch(field(e, "__REALTIME_TIMESTAMP").toLongLong() / 1000)
                                         .toString("yyyy-MM-dd HH:mm:ss")},
                            {"msg", field(e, "MESSAGE").simplified().left(300)},
                            {"entry", e.toVariantMap()}};
    }
    table->setRows(rows);
    status_->clear();
}

void LogsPage::open() {
    const QVariantMap row = table->current();
    if (row.isEmpty()) return;
    const QJsonObject e = QJsonObject::fromVariantMap(row["entry"].toMap());
    QString text = row["time"].toString() + "  " + row["app"].toString() + "\n\n" + field(e, "MESSAGE")
                   + "\n\n" + QString(40, QChar(0x2500)) + "\n";
    for (const QString &k : e.keys())
        if (k != "MESSAGE") text += k + " = " + field(e, k) + "\n";
    if (details_->toPlainText() != text) details_->setPlainText(text);   // keep the scroll position
}

// ---------------------------------------------------------------- system info
SysInfoPage::SysInfoPage(Context &ctx) : Page(ctx, "System Info") {
    auto *head = new QHBoxLayout;
    head->addWidget(heading("System Information"));
    head->addStretch();
    auto *copy = new QPushButton("Copy all");
    connect(copy, &QPushButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(report_); });
    head->addWidget(copy);
    box->addLayout(head);
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    auto *inner = new QWidget;
    auto *h = new QHBoxLayout(inner);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(10);
    for (QWidget *&c : columns_) {
        c = new QWidget;
        auto *v = new QVBoxLayout(c);
        v->setContentsMargins(0, 0, 0, 0);
        v->setSpacing(10);
        h->addWidget(c, 1);
    }
    area->setWidget(inner);
    box->addWidget(area);
}

void SysInfoPage::activate() {
    for (QWidget *c : columns_) {
        while (QLayoutItem *item = c->layout()->takeAt(0)) {
            delete item->widget();
            delete item;
        }
    }
    report_.clear();

    struct Card { QFrame *frame; QGridLayout *grid; int row = 0; };
    const auto card = [this](int column, const QString &title) {
        auto *frame = new QFrame;
        frame->setObjectName("card");
        auto *grid = new QGridLayout(frame);
        grid->setContentsMargins(16, 12, 16, 14);
        grid->setHorizontalSpacing(20);
        grid->setVerticalSpacing(7);
        grid->setColumnStretch(1, 1);
        grid->addWidget(heading(title), 0, 0, 1, 2);
        columns_[column]->layout()->addWidget(frame);
        report_ += "\n" + title + "\n";
        return Card{frame, grid, 1};
    };
    const auto add = [this](Card &c, const QString &name, const QString &value) {
        if (value.trimmed().isEmpty()) return;
        c.grid->addWidget(note(name), c.row, 0, Qt::AlignTop);
        auto *label = new QLabel(value);
        label->setObjectName("value");
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        c.grid->addWidget(label, c.row++, 1);
        report_ += "  " + name + ": " + value + "\n";
    };
    const auto dmi = [](const char *f) { return collect::readFile(QString("/sys/class/dmi/id/") + f).trimmed(); };
    const qlonglong up = collect::readFile("/proc/uptime").section(' ', 0, 0).toDouble();

    Card system = card(0, "Operating system");
    add(system, "OS", QSysInfo::prettyProductName());
    add(system, "Kernel", QSysInfo::kernelVersion());
    add(system, "Architecture", QSysInfo::currentCpuArchitecture());
    add(system, "Hostname", QHostInfo::localHostName());
    add(system, "Booted", QDateTime::currentDateTime().addSecs(-up).toString("yyyy-MM-dd HH:mm"));
    add(system, "Uptime", QString("%1d %2h %3m").arg(up / 86400).arg(up % 86400 / 3600).arg(up % 3600 / 60));

    Card cpu = card(0, "Processor");
    add(cpu, "Model", ctx.cpu.model);
    add(cpu, "Cores", QString("%1 physical, %2 logical").arg(ctx.cpu.physical).arg(ctx.cpu.logical));
    if (ctx.cpu.maxGhz > 0) add(cpu, "Max speed", QString::number(ctx.cpu.maxGhz, 'f', 2) + " GHz");
    for (int i = 0; i < 6; ++i) {
        const QString base = QString("/sys/devices/system/cpu/cpu0/cache/index%1/").arg(i);
        const QString level = collect::readFile(base + "level").trimmed(), type = collect::readFile(base + "type").trimmed();
        if (level.isEmpty()) continue;
        add(cpu, "L" + level + (type == "Data" ? " data" : type == "Instruction" ? " instruction" : "") + " cache",
            collect::readFile(base + "size").trimmed() + " per core group");
    }

    Card hw = card(0, "Hardware");
    add(hw, "Vendor", dmi("sys_vendor"));
    add(hw, "Model", dmi("product_name"));
    add(hw, "Motherboard", (dmi("board_vendor") + " " + dmi("board_name")).trimmed());
    add(hw, "BIOS", (dmi("bios_version") + " " + dmi("bios_date")).trimmed());
    int gpus = 0;
    for (const QString &c : QDir("/sys/class/drm").entryList({"card*"}, QDir::Dirs)) {
        if (c.contains('-')) continue;
        const QString base = "/sys/class/drm/" + c + "/device/";
        const QString vendor = collect::readFile(base + "vendor").trimmed(), id = collect::readFile(base + "device").trimmed();
        const QString driver = QFile::symLinkTarget(base + "driver").section('/', -1);
        const QString name = vendor == "0x10de" ? "NVIDIA" : vendor == "0x1002" ? "AMD" : vendor == "0x8086" ? "Intel" : vendor;
        add(hw, "Graphics", QString("%1 %2 (driver %3)").arg(name, id, driver.isEmpty() ? "none" : driver));
        ++gpus;
    }
    if (!gpus) add(hw, "Graphics", "None detected");

    const auto m = collect::memInfo();
    Card mem = card(1, "Memory");
    add(mem, "RAM", fmtBytes(double(m.value("MemTotal"))));
    add(mem, "Swap", m.value("SwapTotal") ? fmtBytes(double(m.value("SwapTotal"))) : "None");

    Card disk = card(1, "Storage");
    QStringList devices;
    for (const QStorageInfo &s : QStorageInfo::mountedVolumes()) {
        const QString device = QString::fromLocal8Bit(s.device());
        if (!s.isValid() || s.bytesTotal() <= 0 || devices.contains(device) || !collect::showStorage(device, s.fileSystemType()))
            continue;
        devices << device;
        add(disk, s.rootPath(), QString("%1  ·  %2 on %3").arg(fmtBytes(double(s.bytesTotal())),
            QString::fromLatin1(s.fileSystemType()), device));
    }
    if (devices.isEmpty()) add(disk, "Drives", "No physical drives detected");

    Card net = card(1, "Network");
    for (const QNetworkInterface &i : QNetworkInterface::allInterfaces()) {
        if (i.flags() & QNetworkInterface::IsLoopBack || !(i.flags() & QNetworkInterface::IsUp)) continue;
        QStringList ips;
        for (const QNetworkAddressEntry &a : i.addressEntries()) ips << a.ip().toString().section('%', 0, 0);
        if (!ips.isEmpty()) add(net, i.name(), ips.join("\n") + "\nMAC " + i.hardwareAddress());
    }

    Card desk = card(1, "Desktop");
    add(desk, "Desktop", qEnvironmentVariable("XDG_CURRENT_DESKTOP", "N/A"));
    add(desk, "Session", qEnvironmentVariable("XDG_SESSION_TYPE", "N/A"));
    add(desk, "Display manager",
        QFile::symLinkTarget("/etc/systemd/system/display-manager.service").section('/', -1).remove(".service"));
    add(desk, "Qt", QString(qVersion()) + " on " + QGuiApplication::platformName());

    for (QWidget *c : columns_) static_cast<QVBoxLayout *>(c->layout())->addStretch();
}

// ---------------------------------------------------------------- sensors
SensorsPage::SensorsPage(Context &ctx) : Page(ctx, "Sensors") {
    box->addWidget(heading("Temperature Sensors"));
    status_ = note();
    box->addWidget(status_);
    const auto deg = [](const QVariant &v) { return QString::number(v.toDouble(), 'f', 1) + "°C"; };
    const auto hot = [](const QVariant &) { return QColor(255, 140, 0, 28); };
    table = new Table({{"Device", "device", {}, {}, {}}, {"Sensor", "sensor", {}, {}, {}},
                       {"Temperature", "temp", deg, hot, {}}, {"High", "high", deg, {}, {}},
                       {"Critical", "crit", deg, {}, {}}, {"Model / address", "model", {}, {}, {}},
                       {"Driver", "chip", {}, {}, {}}}, "key", 0, Qt::AscendingOrder, {160, 130, 110, 80, 80, 200});
    box->addWidget(table, 1);
}

void SensorsPage::show() {
    const collect::Rows rows = collect::sensors() + nvidia_;
    table->setRows(rows);
    status_->setText(rows.isEmpty() ? QString("No temperature sensors are reported by this machine.")
                                    : QString("%1 sensors").arg(rows.size()));
}

void SensorsPage::tick() {
    show();
    if (!ctx.nvidia || busy_) return;      // NVIDIA's own driver only reports through nvidia-smi
    busy_ = true;
    ctx.runner.run({"nvidia-smi", "--query-gpu=index,name,temperature.gpu", "--format=csv,noheader,nounits"}, this,
                   [this](const Result &r) {
        busy_ = false;
        nvidia_.clear();
        for (const QString &line : r.out.split('\n', Qt::SkipEmptyParts)) {
            const QStringList p = line.split(", ");
            bool ok = false;
            const double t = p.value(2).trimmed().toDouble(&ok);
            if (!r.code && ok)
                nvidia_ << QVariantMap{{"key", "nvidia" + p[0]}, {"device", "NVIDIA GPU"}, {"model", p[1]},
                                       {"chip", "nvidia"}, {"sensor", "GPU " + p[0]}, {"temp", t}};
        }
        show();
    }, {}, 8);
}

// ---------------------------------------------------------------- settings
static QFrame *section(QVBoxLayout *into, const QString &title, QGridLayout **grid) {
    auto *frame = new QFrame;
    frame->setObjectName("card");
    *grid = new QGridLayout(frame);
    (*grid)->setContentsMargins(18, 14, 18, 16);
    (*grid)->setHorizontalSpacing(16);
    (*grid)->setVerticalSpacing(10);
    (*grid)->setColumnStretch(3, 1);
    (*grid)->addWidget(heading(title), 0, 0, 1, 4);
    into->addWidget(frame);
    return frame;
}

SettingsPage::SettingsPage(Context &ctx, Blur *blur)
    : Page(ctx, "Settings"), blur_(blur), startScale_(ctx.settings.scale) {
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    auto *inner = new QWidget;
    auto *v = new QVBoxLayout(inner);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(10);
    area->setWidget(inner);
    box->addWidget(area);
    Settings &s = ctx.settings;

    QGridLayout *g = nullptr;
    section(v, "Appearance", &g);
    g->addWidget(new QLabel("Theme"), 1, 0);
    auto *themes = new QComboBox;
    themes->setObjectName("theme");
    for (const auto &t : theme::list()) themes->addItem(t.second, t.first);
    themes->setCurrentIndex(qMax(0, themes->findData(s.theme)));
    connect(themes, &QComboBox::currentIndexChanged, this, [this, themes] {
        this->ctx.settings.theme = themes->currentData().toString();
        emit changed();
    });
    g->addWidget(themes, 1, 1);
    g->addWidget(new QLabel("Accent color"), 2, 0);
    auto *swatches = new QHBoxLayout;
    for (const QString color : {"#d28616", "#3794d1", "#2fa37c", "#8b6fd1", "#d1548a", "#c94f4f", "#7a8a99"}) {
        auto *b = new QPushButton;
        b->setFixedSize(28, 28);
        b->setToolTip(color);
        b->setStyleSheet(QString("QPushButton { background: %1; border-radius: 14px; padding: 0; }"
                                 "QPushButton:hover { border: 2px solid white; }").arg(color));
        connect(b, &QPushButton::clicked, this, [this, color] { setAccent(color); });
        swatches->addWidget(b);
    }
    auto *custom = new QPushButton("Custom…");
    connect(custom, &QPushButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(theme::accent(), this, "Accent color");
        if (c.isValid()) setAccent(c.name());
    });
    swatches->addWidget(custom);
    swatches->addStretch();
    g->addLayout(swatches, 2, 1, 1, 3);

    const auto slider = [this](QGridLayout *g, int row, const QString &name, int low, int high, int *value) {
        g->addWidget(new QLabel(name), row, 0);
        auto *sl = new QSlider(Qt::Horizontal);
        sl->setObjectName(name);
        sl->setRange(low, high);
        sl->setValue(*value);
        sl->setFixedWidth(280);
        auto *label = new QLabel(QString::number(*value) + "%");
        label->setMinimumWidth(44);
        g->addWidget(sl, row, 1);
        g->addWidget(label, row, 2);
        connect(sl, &QSlider::valueChanged, this, [this, value, label](int v) {
            *value = v;
            label->setText(QString::number(v) + "%");
            restart_->setVisible(this->ctx.settings.scale != startScale_);
            emit changed();
        });
    };
    slider(g, 3, "UI brightness", 50, 160, &s.brightness);
    slider(g, 4, "UI scale", 75, 200, &s.scale);
    restart_ = new QPushButton("Restart to apply scale");
    restart_->hide();
    connect(restart_, &QPushButton::clicked, this, [this] {
        this->ctx.settings.save();
        this->ctx.settings.saveState();
        qputenv("ELVE_SETTINGS", this->ctx.settings.toJson());
        const QString image = qEnvironmentVariable("APPIMAGE");
        if (QProcess::startDetached(image.isEmpty() ? QApplication::applicationFilePath() : image, {}))
            QApplication::quit();
    });
    g->addWidget(restart_, 5, 1, Qt::AlignLeft);

    section(v, "Window background", &g);
    slider(g, 1, "Transparency", 0, 90, &s.transparency);
    auto *blurBox = new QCheckBox("Blur what is behind the window (ext-background-effect-v1)");
    blurBox->setObjectName("blur");
    blurBox->setChecked(s.blur);
    connect(blurBox, &QCheckBox::toggled, this, [this](bool on) {
        this->ctx.settings.blur = on;
        emit changed();
    });
    g->addWidget(blurBox, 2, 0, 1, 4);
    blurStatus_ = note();
    g->addWidget(blurStatus_, 3, 0, 1, 4);
    g->addWidget(note("Only the background fades; text and graphs stay solid."), 4, 0, 1, 4);

    section(v, "Monitoring", &g);
    g->addWidget(new QLabel("Update interval"), 1, 0);
    auto *interval = new QComboBox;
    interval->setObjectName("interval");
    for (int seconds : {1, 2, 3, 5, 10})
        interval->addItem(seconds == 1 ? QString("1 second") : QString("%1 seconds").arg(seconds), seconds);
    if (interval->findData(s.interval) < 0) interval->addItem(QString("%1 seconds").arg(s.interval), s.interval);
    interval->setCurrentIndex(interval->findData(s.interval));
    connect(interval, &QComboBox::currentIndexChanged, this, [this, interval] {
        this->ctx.settings.interval = interval->currentData().toInt();
        emit changed();
    });
    g->addWidget(interval, 1, 1, Qt::AlignLeft);
    auto *keep = new QCheckBox("Keep monitoring while minimized");
    keep->setObjectName("keep");
    keep->setChecked(s.keepMonitoring);
    connect(keep, &QCheckBox::toggled, this, [this](bool on) {
        this->ctx.settings.keepMonitoring = on;
        emit changed();
    });
    g->addWidget(keep, 2, 0, 1, 4);
    g->addWidget(note("Off: nothing is read while the window is minimized. On: graphs keep their history."), 3, 0, 1, 4);

    section(v, "Process list", &g);
    const auto option = [this, g](int row, const QString &text, bool *value) {
        auto *b = new QCheckBox(text);
        b->setChecked(*value);
        connect(b, &QCheckBox::toggled, this, [this, value](bool on) {
            *value = on;
            emit changed();
        });
        g->addWidget(b, row, 0, 1, 4);
    };
    option(1, "Show disk I/O per process (uses a little more CPU)", &s.showProcessDiskIO);
    option(2, "Show GPU usage per process (other users' processes need root)", &s.showProcessGPU);
    saveStatus_ = note("Version " + QApplication::applicationVersion() + ". Settings are saved to " + Settings::file());
    saveStatus_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    saveStatus_->setWordWrap(true);
    v->addWidget(saveStatus_);
    v->addStretch();
}

void SettingsPage::activate() {
    if (!Settings::saveError().isEmpty()) saveStatus_->setText(Settings::saveError());
    if (blur_) blurStatus_->setText(blur_->status());
}

void SettingsPage::setAccent(const QString &color) {
    ctx.settings.accent = color;
    emit changed();
}
