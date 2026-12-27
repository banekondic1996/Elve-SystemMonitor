#include "mainwindow.h"

#include <QCloseEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QStyleHints>
#include <QApplication>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QWindow>

// ---------------------------------------------------------------- context
Context::Context() { nvidia = !QStandardPaths::findExecutable("nvidia-smi").isEmpty(); }

void Context::reset() {
    cpu.reset();
    processes.reset();
    net.reset();
    disk.reset();
    fdinfo.reset();
}

void Context::pollNvidia() {
    if (!nvidia || busyTotal) return;
    busyTotal = true;
    runner.run({"nvidia-smi", "--query-gpu=utilization.gpu", "--format=csv,noheader,nounits"}, &runner,
               [this](const Result &r) {
        busyTotal = false;
        double sum = 0;
        int n = 0;
        for (const QString &line : r.out.split('\n')) {
            bool ok = false;
            const double v = line.trimmed().toDouble(&ok);
            if (ok) {
                sum += v;
                ++n;
            }
        }
        nvidiaTotal = !r.code && n ? sum / n : -1;
    }, {}, 8);
}

QHash<int, collect::GpuUse> Context::gpuPerProcess() {
    if (nvidia && !busyProcs) {
        busyProcs = true;
        runner.run({"nvidia-smi", "pmon", "-c", "1", "-s", "um"}, &runner, [this](const Result &r) {
            busyProcs = false;
            if (r.code) return;
            QStringList cols;
            nvidiaProcs.clear();
            for (const QString &line : r.out.split('\n', Qt::SkipEmptyParts)) {
                QString s = line.simplified();
                if (s.startsWith('#')) {
                    if (cols.isEmpty()) cols = s.mid(1).trimmed().split(' ');
                    continue;
                }
                const QStringList p = s.split(' ');
                const auto value = [&](const char *name) { return p.value(cols.indexOf(name)).toDouble(); };
                const int pid = int(value("pid"));
                if (pid > 0) nvidiaProcs[pid] = {value("sm"), quint64(value("fb")) << 20};
            }
        }, {}, 8);
    }
    auto out = fdinfo.sample();
    for (auto it = nvidiaProcs.constBegin(); it != nvidiaProcs.constEnd(); ++it) out[it.key()] = it.value();
    return out;
}

// ---------------------------------------------------------------- window
namespace {
class Background : public QWidget {        // paints the window with the chosen transparency
public:
    explicit Background(const Settings &s) : settings(s) {}
    const Settings &settings;
protected:
    void paintEvent(QPaintEvent *) override {
        QColor c = theme::background();
        c.setAlphaF(1.0 - settings.transparency / 100.0);
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);   // replace, never pile up
        p.fillRect(rect(), c);
    }
};

QFrame *panel(const char *name = "panel") {
    auto *f = new QFrame;
    f->setObjectName(name);
    return f;
}

class StatCard : public QFrame {
public:
    explicit StatCard(std::function<void()> open) : open_(open) {
        setObjectName("stat");
        setCursor(Qt::PointingHandCursor);
    }
protected:
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint())) open_();
    }
private:
    std::function<void()> open_;
};
}

MainWindow::MainWindow() {
    theme::apply(ctx.settings);
    setAttribute(Qt::WA_TranslucentBackground);      // must be set before the window is shown
    setWindowTitle("Elve System Monitor");
    resize(ctx.settings.width, ctx.settings.height);
    setMinimumSize(1000, 600);
    winId();
    blur_ = new Blur(windowHandle());

    auto *root = new Background(ctx.settings);
    setCentralWidget(root);
    auto *outer = new QVBoxLayout(root);
    outer->setContentsMargins(8, 8, 8, 8);
    outer->setSpacing(12);

    auto *top = panel("top");
    auto *row = new QHBoxLayout(top);
    row->setContentsMargins(12, 9, 12, 9);
    row->setSpacing(12);
    row->addStretch();
    struct Card { const char *name, *graph; int width; };
    for (const Card &c : {Card{"CPU", "cpu", 98}, Card{"GPU", "gpu", 98}, Card{"MEMORY", "memory", 100},
                          Card{"DISK", "disk", 84}, Card{"DISK I/O", "diskio", 132}, Card{"NETWORK", "network", 129},
                          Card{"TEMP", "temp", 130}}) {
        const QString graph = c.graph;
        auto *card = new StatCard([this, graph] { openGraph(graph); });
        card->setToolTip("Open the graph");
        card->setMinimumWidth(c.width);       // so changing numbers do not move the cards around
        auto *v = new QVBoxLayout(card);
        v->setContentsMargins(12, 12, 12, 12);
        v->setSpacing(4);
        auto *head = new QLabel(c.name), *value = new QLabel("—"), *detail = new QLabel(" ");
        head->setObjectName("statTitle");
        value->setObjectName("statValue");
        detail->setObjectName("note");
        for (QLabel *l : {head, value, detail}) {
            l->setAlignment(Qt::AlignCenter);
            v->addWidget(l);
        }
        cards[c.name] = {value, detail};
        row->addWidget(card);
    }
    row->addStretch();
    outer->addWidget(top);

    auto *body = new QHBoxLayout;
    body->setSpacing(10);
    outer->addLayout(body, 1);
    auto *side = panel();
    side->setFixedWidth(174);
    auto *sideBox = new QVBoxLayout(side);
    sideBox->setContentsMargins(3, 12, 3, 8);
    sidebar_ = new QListWidget;
    sidebar_->setObjectName("sidebar");
    sideBox->addWidget(sidebar_);
    body->addWidget(side);

    stack_ = new QStackedWidget;
    body->addWidget(stack_, 1);
    auto *processes = new ProcessesPage(ctx);
    auto *settings = new SettingsPage(ctx, blur_);
    pages = {processes, new PerformancePage(ctx), new DiskIoPage(ctx), new NetworkPage(ctx), new UsersPage(ctx),
             new StartupPage(ctx), new CronPage(ctx), new ServicesPage(ctx), new LogsPage(ctx),
             new SysInfoPage(ctx), new SensorsPage(ctx), settings};
    for (Page *p : pages) {
        stack_->addWidget(p);
        sidebar_->addItem(p->title);
    }
    // restyling is costly, so sliders are applied after a short pause
    themeDelay_.setSingleShot(true);
    themeDelay_.setInterval(60);
    connect(&themeDelay_, &QTimer::timeout, this, [this] { theme::apply(ctx.settings); centralWidget()->update(); });
    connect(settings, &SettingsPage::changed, this, [this] { settingsChanged(); });
    connect(sidebar_, &QListWidget::currentRowChanged, this, [this](int i) { showPage(i); });

    Series::interval = ctx.settings.interval;
    timer_.setInterval(ctx.settings.interval * 1000);
    connect(&timer_, &QTimer::timeout, this, [this] { tick(); });
    blur_->setEnabled(ctx.settings.blur);
    const auto retheme = [this] { if (ctx.settings.theme == "system") themeDelay_.start(); };
    new theme::SystemWatcher(this, retheme);
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, this, retheme);
    sidebar_->setCurrentRow(qMin(ctx.settings.tab, int(pages.size()) - 1));
    // a resize or tab change is written shortly afterwards, so it survives being killed or logged out
    saveDelay_.setSingleShot(true);
    saveDelay_.setInterval(500);
    connect(&saveDelay_, &QTimer::timeout, this, [this] { ctx.settings.saveState(); });
}

void MainWindow::openGraph(const QString &key) {
    showPage(1);
    static_cast<PerformancePage *>(pages[1])->expand(key);
}

void MainWindow::resizeEvent(QResizeEvent *e) {
    QMainWindow::resizeEvent(e);
    if (isMaximized() || isFullScreen() || !isVisible()) return;
    ctx.settings.width = width();
    ctx.settings.height = height();
    saveDelay_.start();
}

void MainWindow::sample() {
    Data &d = ctx.data;
    const auto cpu = ctx.cpu.sample();
    d.ctxtPerSec = cpu.ctxtPerSec;
    const auto m = collect::memInfo();
    const double total = double(m.value("MemTotal", 1)), used = total - double(m.value("MemAvailable"));
    const double swapTotal = double(m.value("SwapTotal")), swapUsed = swapTotal - double(m.value("SwapFree"));
    const auto netNow = collect::netBytes();
    const auto net = ctx.net.update(netNow.first, netNow.second);
    const auto diskNow = collect::diskBytes();
    const auto disk = ctx.disk.update(diskNow.first, diskNow.second);
    const double temp = collect::temperature();
    ctx.pollNvidia();
    const double gpu = ctx.nvidiaTotal >= 0 ? ctx.nvidiaTotal : collect::amdGpuBusy();

    d.history["cpu"].push(cpu.total);
    d.history["memory"].push(used / total * 100);
    d.history["swap"].push(swapTotal > 0 ? swapUsed / swapTotal * 100 : 0);
    d.history["down"].push(net.first / 1024);
    d.history["up"].push(net.second / 1024);
    if (temp >= 0) d.history["temp"].push(temp);
    if (gpu >= 0) d.history["gpu"].push(gpu);
    d.history["read"].push(disk.first / 1048576);
    d.history["write"].push(disk.second / 1048576);
    for (auto it = cpu.cores.constBegin(); it != cpu.cores.constEnd(); ++it) d.cores[it.key()].push(it.value());

    const auto card = [this](const char *name, const QString &value, const QString &detail) {
        cards[name].first->setText(value);
        cards[name].second->setText(detail);
    };
    const QStorageInfo root = QStorageInfo::root();
    const double size = root.bytesTotal(), taken = size - root.bytesFree();
    const auto f1 = [](double v) { return QString::number(v, 'f', 1); };
    const double full = taken / qMax(taken + root.bytesAvailable(), 1.0) * 100;
    d.history["disk"].push(full);
    card("CPU", f1(cpu.total) + "%", "CPU usage");
    card("GPU", gpu < 0 ? "N/A" : QString::number(gpu, 'f', 0) + "%", "GPU usage");
    card("MEMORY", f1(used / total * 100) + "%", f1(used / (1 << 30)) + "/" + f1(total / (1 << 30)) + " GB");
    card("DISK", QString::number(full, 'f', 0) + "%",
         QString("%1G/%2G").arg(taken / (1 << 30), 0, 'f', 0).arg(size / (1 << 30), 0, 'f', 0));
    card("DISK I/O", "↓ " + f1(disk.first / 1048576) + " MB/s", "↑ " + f1(disk.second / 1048576) + " MB/s");
    card("NETWORK", "↓ " + f1(net.first / 1024) + " KB/s", "↑ " + f1(net.second / 1024) + " KB/s");
    card("TEMP", temp < 0 ? "N/A" : f1(temp) + "°C", "CPU temperature");
}

void MainWindow::tick() {
    sample();
    if (paused_) return;                  // minimized, but asked to keep the history going
    static_cast<Page *>(stack_->currentWidget())->tick();
    // Always repaint: on Wayland the missing frame callback is how a minimized window is noticed
    // by compositors that do not send the "suspended" state.
    centralWidget()->update();
}

void MainWindow::showPage(int index) {
    if (sidebar_->currentRow() != index) {
        sidebar_->setCurrentRow(index);      // comes back here through the signal
        return;
    }
    stack_->setCurrentIndex(index);
    ctx.settings.tab = index;
    saveDelay_.start();
    if (!paused_) pages[index]->activate();
}

void MainWindow::settingsChanged() {
    if (!ctx.settings.save()) static_cast<SettingsPage *>(pages.last())->activate();
    if (Series::interval != ctx.settings.interval) {
        Series::interval = ctx.settings.interval;
        timer_.setInterval(Series::interval * 1000);
        for (Series &series : ctx.data.history) series = {};       // charts point at these objects
        for (Series &series : ctx.data.cores) series = {};
    }
    themeDelay_.start();
    blur_->setEnabled(ctx.settings.blur);
    centralWidget()->update();
}

// ---------------------------------------------------------------- no work while minimized
void MainWindow::updatePaused() {
    const bool hidden = !isVisible() || isMinimized() || (windowHandle() && !windowHandle()->isExposed());
    if (hidden == paused_) return;
    paused_ = hidden;
    if (hidden) {
        if (!ctx.settings.keepMonitoring) timer_.stop();
        return;
    }
    if (timer_.isActive()) {                // kept running: nothing to prime
        pages[stack_->currentIndex()]->activate();
        tick();
        return;
    }
    ctx.reset();
    ctx.cpu.sample();                       // prime the counters, show real values shortly after
    const auto n = collect::netBytes(), d = collect::diskBytes();
    ctx.net.update(n.first, n.second);
    ctx.disk.update(d.first, d.second);
    pages[stack_->currentIndex()]->activate();
    QTimer::singleShot(500, this, [this] { if (!paused_) tick(); });
    timer_.start();
}

void MainWindow::changeEvent(QEvent *e) {
    QMainWindow::changeEvent(e);
    if (e->type() == QEvent::WindowStateChange) updatePaused();
}

void MainWindow::showEvent(QShowEvent *e) {
    QMainWindow::showEvent(e);
    if (!filtered_) {
        windowHandle()->installEventFilter(this);      // expose events
        filtered_ = true;
    }
    QTimer::singleShot(0, this, [this] { updatePaused(); });
}

void MainWindow::hideEvent(QHideEvent *e) {
    QMainWindow::hideEvent(e);
    updatePaused();
}

bool MainWindow::eventFilter(QObject *o, QEvent *e) {
    if (e->type() == QEvent::Expose) QTimer::singleShot(0, this, [this] { updatePaused(); });
    return QMainWindow::eventFilter(o, e);
}

void MainWindow::closeEvent(QCloseEvent *e) {
    timer_.stop();
    ctx.settings.saveState();
    QMainWindow::closeEvent(e);
}
