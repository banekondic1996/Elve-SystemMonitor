#include "pages.h"

#include <QButtonGroup>
#include <QGridLayout>
#include <QItemSelectionModel>
#include <QScrollArea>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <cstdlib>

struct ChartDef { const char *key, *title, *color, *unit; double max; };
static const ChartDef CHARTS[] = {             // shown in this order, three to a row
    {"cpu", "CPU Usage", "#00e0a4", "%", 100}, {"memory", "Memory Usage", "#1593ff", "%", 100},
    {"gpu", "GPU Usage", "#ffd000", "%", 100},
    {"read", "Disk Read", "#00d45a", "MB/s", 0}, {"write", "Disk Write", "#ff6a00", "MB/s", 0},
    {"temp", "Temperature", "#ff2d3f", "°C", 100},
    {"down", "Network Download", "#d63cff", "KB/s", 0}, {"up", "Network Upload", "#ff8c00", "KB/s", 0},
    {"disk", "Disk Usage", "#00d0ff", "%", 100}};

static QString uptime() {
    const qlonglong up = collect::readFile("/proc/uptime").section(' ', 0, 0).toDouble();
    return QString("%1d %2h %3m").arg(up / 86400).arg(up % 86400 / 3600).arg(up % 3600 / 60);
}

static QWidget *titled(const QString &title, QWidget *w) {
    auto *box = new QWidget;
    auto *v = new QVBoxLayout(box);
    v->setContentsMargins(0, 0, 0, 0);
    v->addWidget(note(title));
    v->addWidget(w);
    return box;
}

// ---------------------------------------------------------------- CPU
CpuDetail::CpuDetail(Context &ctx) : ctx(ctx) {
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    box->addWidget(note(ctx.cpu.model));
    stats = new Stats({"Utilization", "Speed (avg)", "Fastest core", "Max speed", "Processes", "Threads",
                       "Running threads", "Cores / logical", "Context switches", "Load (1/5/15)", "Uptime"}, 6);
    box->addWidget(stats);

    auto *modes = new QHBoxLayout;
    auto *group = new QButtonGroup(this);
    const QStringList names{"Overall", "All logical cores"};
    for (int i = 0; i < names.size(); ++i) {
        auto *b = new QPushButton(names[i]);
        b->setCheckable(true);
        b->setChecked(i == 0);
        group->addButton(b, i);
        modes->addWidget(b);
    }
    modes->addStretch();
    connect(group, &QButtonGroup::idClicked, this, [this](int i) { showCores(i == 1); });
    box->addLayout(modes);

    views_ = new QStackedWidget;
    total_ = new Chart("CPU usage", &ctx.data.history["cpu"], QColor("#00e0a4"), "%", 100);
    views_->addWidget(total_);

    procs = new Table({{"PID", "pid", {}, {}, {}}, {"Process", "name", {}, {}, "cmd"}, {"Threads", "threads", {}, {}, {}},
                       {"CPU %", "cpu", fmtPercent, {}, {}}}, "pid", 2, Qt::DescendingOrder, {70, 180, 80});
    threads = new Table({{"TID", "tid", {}, {}, {}}, {"Thread", "name", {}, {}, {}}, {"State", "state", {}, {}, {}},
                         {"CPU %", "cpu", fmtPercent, {}, {}}, {"Core", "core", {}, {}, {}}},
                        "tid", 3, Qt::DescendingOrder, {70, 150, 60, 70});
    // only on a real click: the refresh itself restores the selection
    connect(procs, &QTableView::clicked, this, [this] { loadThreads(); });
    connect(procs->selectionModel(), &QItemSelectionModel::currentChanged, this, [this] { loadThreads(); });
    auto *tables = new QSplitter;
    tables->addWidget(titled("Processes (select one to see its threads)", procs));
    tables->addWidget(titled("Threads", threads));
    auto *split = new QSplitter(Qt::Vertical);
    split->addWidget(views_);
    split->addWidget(tables);
    split->setChildrenCollapsible(false);
    split->setSizes({320, 260});
    box->addWidget(split, 1);
}

void CpuDetail::showCores(bool cores) {
    wantCores_ = cores;
    views_->setCurrentIndex(cores && grid_ ? 1 : 0);
}

void CpuDetail::loadThreads() {
    const QVariantMap row = procs->current();
    threads->setRows(row.isEmpty() ? collect::Rows() : scanner_.scan(row["pid"].toInt()));
}

void CpuDetail::refresh() {
    Data &d = ctx.data;
    if (!grid_ && !d.cores.isEmpty()) {
        auto *area = new QScrollArea;
        area->setWidgetResizable(true);
        auto *inner = new QWidget;
        auto *grid = new QGridLayout(inner);
        grid->setContentsMargins(0, 0, 0, 0);
        const int n = d.cores.size(), cols = n <= 4 ? 2 : n <= 32 ? 4 : 6;
        int i = 0;
        for (auto it = d.cores.begin(); it != d.cores.end(); ++it, ++i) {
            auto *c = new Chart("CPU " + QString::number(it.key()), &it.value(), QColor("#00e0a4"), "%", 100, false, 120);
            cores_[it.key()] = c;
            grid->addWidget(c, i / cols, i % cols);
        }
        area->setWidget(inner);
        grid_ = area;
        views_->addWidget(area);
        showCores(wantCores_);
    }
    const auto freqs = collect::Cpu::frequencies();
    const auto counts = collect::threadCounts();
    const auto ghz = [](double v) { return v > 0 ? QString::number(v, 'f', 2) + " GHz" : QString("not reported"); };
    double sum = 0, fastest = 0;
    for (double f : freqs) {
        sum += f;
        fastest = qMax(fastest, f);
    }
    double load[3] = {0, 0, 0};
    getloadavg(load, 3);
    stats->set("Utilization", fmtPercent(d.history["cpu"].last()));
    stats->set("Speed (avg)", ghz(freqs.isEmpty() ? 0 : sum / freqs.size()));
    stats->set("Fastest core", ghz(fastest));
    stats->set("Max speed", ghz(ctx.cpu.maxGhz));
    stats->set("Processes", QString::number(collect::processCount()));
    stats->set("Threads", QString::number(counts.second));
    stats->set("Running threads", QString::number(counts.first));
    stats->set("Cores / logical", QString("%1 / %2").arg(ctx.cpu.physical).arg(ctx.cpu.logical));
    stats->set("Context switches", QLocale().toString(qlonglong(d.ctxtPerSec)) + "/s");
    stats->set("Load (1/5/15)", QString("%1 %2 %3").arg(load[0], 0, 'f', 2).arg(load[1], 0, 'f', 2).arg(load[2], 0, 'f', 2));
    stats->set("Uptime", uptime());
    total_->update();
    for (auto it = cores_.begin(); it != cores_.end(); ++it) {
        it.value()->title = "CPU " + QString::number(it.key())
            + (freqs.contains(it.key()) ? " · " + ghz(freqs[it.key()]) : QString());
        it.value()->update();
    }
    procs->setRows(ctx.processes.scan());
    loadThreads();
}

// ---------------------------------------------------------------- memory
MemoryDetail::MemoryDetail(Context &ctx) : ctx(ctx) {
    auto *box = new QVBoxLayout(this);
    box->setContentsMargins(0, 0, 0, 0);
    stats = new Stats({"In use", "Available", "Total", "Free", "Cached", "Buffers", "Shared", "Slab (kernel)",
                       "Apps (anonymous)", "Mapped files", "Committed", "Commit limit", "Swap used", "Swap total",
                       "Waiting to be written", "Huge pages"}, 6);
    box->addWidget(stats);
    bar = new SplitBar;
    box->addWidget(bar);
    auto *charts = new QWidget;
    auto *h = new QHBoxLayout(charts);
    h->setContentsMargins(0, 0, 0, 0);
    usage_ = new Chart("Memory", &ctx.data.history["memory"], QColor("#1593ff"), "%", 100);
    swap_ = new Chart("Swap", &ctx.data.history["swap"], QColor("#d63cff"), "%", 100);
    h->addWidget(usage_, 2);
    h->addWidget(swap_, 1);
    const auto size = [](const QVariant &v) { return fmtBytes(v.toDouble()); };
    top = new Table({{"PID", "pid", {}, {}, {}}, {"Process", "name", {}, {}, "cmd"}, {"Memory", "mem", size, {}, {}},
                     {"% of RAM", "share", fmtPercent, {}, {}}, {"User", "user", {}, {}, {}}},
                    "pid", 2, Qt::DescendingOrder, {70, 260, 110, 90});
    auto *split = new QSplitter(Qt::Vertical);
    split->addWidget(charts);
    split->addWidget(titled("Processes using the most memory", top));
    split->setChildrenCollapsible(false);
    split->setSizes({230, 230});
    box->addWidget(split, 1);
}

void MemoryDetail::refresh() {
    const auto m = collect::memInfo();
    const double total = double(m.value("MemTotal", 1)), available = double(m.value("MemAvailable"));
    const double swapTotal = double(m.value("SwapTotal")), swapUsed = swapTotal - double(m.value("SwapFree"));
    const double cache = double(m.value("Cached") + m.value("SReclaimable"));
    const auto set = [this](const char *name, double v) { stats->set(name, fmtBytes(v)); };
    set("In use", total - available);
    set("Available", available);
    set("Total", total);
    set("Free", m.value("MemFree"));
    set("Cached", cache);
    set("Buffers", m.value("Buffers"));
    set("Shared", m.value("Shmem"));
    set("Slab (kernel)", m.value("Slab"));
    set("Apps (anonymous)", m.value("AnonPages"));
    set("Mapped files", m.value("Mapped"));
    set("Committed", m.value("Committed_AS"));
    set("Commit limit", m.value("CommitLimit"));
    set("Swap used", swapUsed);
    set("Swap total", swapTotal);
    set("Waiting to be written", m.value("Dirty") + m.value("Writeback"));
    set("Huge pages", m.value("HugePages_Total") * m.value("Hugepagesize"));
    // parts add up to the total: in use, then what could be given back, then untouched
    const double free = double(m.value("MemFree")), used = total - available;
    bar->setParts({{"In use", used, QColor("#1593ff")},
                   {"Cache and buffers (reclaimable)", qMax(0.0, total - used - free), QColor("#00e0a4")},
                   {"Free", free, QColor(127, 127, 127, 90)}});
    usage_->update();
    swap_->update();
    collect::Rows rows = ctx.processes.scan();
    for (QVariantMap &r : rows) r["share"] = r["mem"].toDouble() / total * 100;
    top->setRows(rows);
}

// ---------------------------------------------------------------- page
PerformancePage::PerformancePage(Context &ctx) : Page(ctx, "Performance") {
    stack_ = new QStackedWidget;
    box->addWidget(stack_);
    auto *area = new QScrollArea;
    area->setWidgetResizable(true);
    auto *inner = new QWidget;
    auto *grid = new QGridLayout(inner);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(10);
    int n = 0;
    for (const ChartDef &d : CHARTS) {
        auto *c = new Chart(d.title, &ctx.data.history[d.key], QColor(d.color), d.unit, d.max, true, 140);
        const QString key = d.key;
        connect(c, &Chart::clicked, this, [this, key] { expand(key); });
        grid->addWidget(c, n / 3, n % 3);
        charts << c;
        ++n;
    }
    area->setWidget(inner);
    stack_->addWidget(area);
    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(esc, &QShortcut::activated, this, [this] { collapse(); });
}

static const ChartDef *chartDef(const QString &key) {
    for (const ChartDef &c : CHARTS)
        if (key == c.key) return &c;
    return nullptr;
}

// `key` is a chart, or "diskio" / "network" for the two halves side by side
void PerformancePage::expand(const QString &key) {
    collapse();
    const QStringList keys = key == "diskio" ? QStringList{"read", "write"}
                             : key == "network" ? QStringList{"down", "up"} : QStringList{key};
    const ChartDef *d = chartDef(keys.first());
    if (!d) return;
    detail_ = new QWidget;
    auto *v = new QVBoxLayout(detail_);
    v->setContentsMargins(0, 0, 0, 0);
    auto *head = new QHBoxLayout;
    head->addWidget(heading(key == "diskio" ? "Disk I/O" : key == "network" ? "Network" : d->title));
    head->addStretch();
    auto *close = new QPushButton("✕");
    close->setObjectName("close");
    close->setToolTip("Close (Esc)");
    connect(close, &QPushButton::clicked, this, [this] { collapse(); });
    head->addWidget(close);
    v->addLayout(head);
    expanded = key;
    if (key == "cpu") {
        cpu = new CpuDetail(ctx);
        v->addWidget(cpu, 1);
    } else if (key == "memory") {
        memory = new MemoryDetail(ctx);
        v->addWidget(memory, 1);
    } else {
        for (const QString &k : keys) {
            const ChartDef *c = chartDef(k);
            auto *chart = new Chart(c->title, &ctx.data.history[k], QColor(c->color), c->unit, c->max);
            v->addWidget(chart, 1);
            auto *summary = note();
            v->addWidget(summary);
            singles_ << qMakePair(chart, summary);
        }
    }
    stack_->addWidget(detail_);
    stack_->setCurrentWidget(detail_);
    tick();
}

void PerformancePage::collapse() {
    if (!detail_) return;
    stack_->setCurrentIndex(0);
    stack_->removeWidget(detail_);
    detail_->deleteLater();
    detail_ = nullptr;
    cpu = nullptr;
    memory = nullptr;
    singles_.clear();
    expanded.clear();
}

void PerformancePage::tick() {
    if (cpu) return cpu->refresh();
    if (memory) return memory->refresh();
    if (singles_.isEmpty()) {
        for (Chart *c : charts) c->update();
        return;
    }
    for (const auto &[chart, summary] : singles_) {
        const auto &v = chart->series->values;
        if (v.isEmpty()) {
            summary->setText("No readings. This machine may not report this sensor.");
        } else {
            double lo = v[0], hi = v[0], sum = 0;
            for (double x : v) {
                lo = qMin(lo, x);
                hi = qMax(hi, x);
                sum += x;
            }
            summary->setText(QString("Now %1 %5    Min %2    Average %3    Max %4").arg(v.last(), 0, 'f', 1)
                                 .arg(lo, 0, 'f', 1).arg(sum / v.size(), 0, 'f', 1).arg(hi, 0, 'f', 1).arg(chart->unit));
        }
        chart->update();
    }
}
