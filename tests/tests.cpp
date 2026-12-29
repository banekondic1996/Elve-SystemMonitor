#include <QtTest>
#include <QApplication>
#include <QDialog>
#include <QMenu>
#include <QClipboard>
#include <QFrame>
#include <QMessageBox>
#include <QProcess>
#include <QSlider>
#include <QCheckBox>
#include <QComboBox>
#include <QListWidget>
#include <QLineEdit>
#include <QTabWidget>
#include <QDialogButtonBox>
#include <signal.h>
#include <unistd.h>

#include "mainwindow.h"

static QStringList messages;

class Tests : public QObject {
    Q_OBJECT
    QTemporaryDir home;
    QString shots = qEnvironmentVariable("SHOTS", "/tmp");
    MainWindow *w = nullptr;

    template <class T> T *page(int i) { return static_cast<T *>(w->pages[i]); }
    void shot(const QString &n) { w->grab().save(shots + "/" + n + ".png"); }
    // answers any modal box, recording its text
    void autoAnswer() {
        auto *t = new QTimer(this);
        connect(t, &QTimer::timeout, this, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                messages << box->text();
                if (auto *yes = box->button(QMessageBox::Yes)) yes->click();
                else box->accept();
            }
        });
        t->start(50);
    }

private slots:
    void initTestCase() {
        qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
        autoAnswer();
    }

    void parsers() {
        const auto rows = collect::parseW(
            " 10:00 up 1 day\nUSER     TTY      FROM             LOGIN@   IDLE   JCPU   PCPU  WHAT\n"
            "bane     pts/1    192.168.1.20     09:12    1:23m  0.10s  0.05s vim a b\n"
            "bane     tty2     -                Mon09    2days  5:02   0.01s session\n");
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0]["TTY"].toString(), "pts/1");
        QCOMPARE(rows[0]["WHAT"].toString(), "vim a b");
        QVERIFY(collect::killableTty("pts/1") && collect::killableTty("tty2") && !collect::killableTty(":0"));

        collect::Connections c;
        const QString head = "tcp ESTAB 0 0 10.0.0.2:5000 [::ffff:1.2.3.4]:443 users:((\"curl\",pid=1,fd=3))\n";
        c.update(head + "\t cubic bytes_sent:1000 bytes_received:2000\n"
                 "udp ESTAB 0 0 10.0.0.2:5001 8.8.8.8:443\n", 1000);
        const auto r = c.update(head + "\t cubic bytes_sent:3000 bytes_received:6000\n"
                                "udp ESTAB 0 0 10.0.0.2:5001 8.8.8.8:443\n"
                                "tcp ESTAB 0 0 127.0.0.1:1 127.0.0.1:2\n", 3000);
        QCOMPARE(r.size(), 2);
        QCOMPARE(r[0]["ip"].toString(), "1.2.3.4");
        QCOMPARE(r[0]["up"].toDouble(), 1000.0);
        QCOMPARE(r[0]["down"].toDouble(), 2000.0);
        QVERIFY(!r[1].contains("up"));

        const auto jobs = collect::cronJobs({"# c", "A=1", "0 1 * * * /bin/x  -y", "@reboot echo hi"});
        QCOMPARE(jobs.size(), 2);
        QCOMPARE(jobs[0].command, "/bin/x  -y");
        QCOMPARE(jobs[1].schedule, "@reboot");
        QCOMPARE(collect::desktopQuote("plain"), "plain");
        QCOMPARE(collect::desktopQuote("a b"), "\"a b\"");
        QCOMPARE(collect::desktopQuote("50%"), "50%%");
    }

    void logsAndStorage() {
        QVERIFY(!collect::showStorage("/dev/vda", "ext4"));
        QVERIFY(!collect::showStorage("tmpfs", "tmpfs"));
        QVERIFY(collect::showStorage("/dev/nvme0n1p2", "ext4"));
        auto a = collect::parseLogLine("2026-12-27T10:11:12.5+01:00 host sshd[12]: Accepted key", "auth.log");
        QCOMPARE(a["time"].toString(), "2026-12-27 10:11:12");
        QCOMPARE(a["app"].toString(), "sshd");
        QCOMPARE(a["msg"].toString(), "Accepted key");
        a = collect::parseLogLine("Dec 27 10:11:12 host kernel: usb", "syslog");
        QCOMPARE(a["app"].toString(), "kernel");
        a = collect::parseLogLine("plain text: here", "x.log");
        QCOMPARE(a["app"].toString(), "x.log");
        QCOMPARE(a["msg"].toString(), "plain text: here");
        QTemporaryDir d;
        QFile f(d.path() + "/a.log");
        QVERIFY(f.open(QIODevice::WriteOnly));
        QFile::link("/etc/passwd", d.path() + "/link.log");
        QCOMPARE(collect::logFiles(d.path()), QStringList{d.path() + "/a.log"});
        QFile k(d.path() + "/kdeglobals");
        QVERIFY(k.open(QIODevice::WriteOnly));
        k.write("[Colors:Window]\nBackgroundNormal=10,20,30\nForegroundNormal=200,210,220\n[General]\nAccentColor=1,2,3\n");
        k.close();
        const auto c = theme::kdeColors(k.fileName());
        QCOMPARE(c.window, QColor(10, 20, 30));
        QCOMPARE(c.accent, QColor(1, 2, 3));
    }

    void window() {
        w = new MainWindow;
        w->resize(1200, 800);
        w->show();
        QTRY_VERIFY(!w->paused());
        static QProcess load;
        load.start("sh", {"-c", "while :; do :; done"});
        QTest::qWait(9000);
        shot("processes");
        QVERIFY(page<ProcessesPage>(0)->table->rows().size() > 5);
    }

    void graphs() {
        auto *p = page<PerformancePage>(1);
        w->showPage(1);
        QTest::qWait(500);
        shot("performance");
        for (Chart *c : p->charts) {
            emit c->clicked();
            QVERIFY(!p->expanded.isEmpty());
            QTest::qWait(50);
            p->collapse();
            QVERIFY(p->expanded.isEmpty());
        }
        QTest::mouseClick(p->charts[0], Qt::LeftButton);
        QCOMPARE(p->expanded, "cpu");
        p->cpu->procs->selectRow(0);
        QTest::qWait(4500);
        QVERIFY(!p->cpu->threads->rows().isEmpty());
        QVERIFY(p->cpu->stats->get("Threads").toInt() > p->cpu->stats->get("Processes").toInt());
        shot("cpu");
        p->cpu->showCores(true);
        QTest::qWait(300);
        shot("cores");
        p->expand("memory");
        QTest::qWait(2500);
        QVERIFY(!p->memory->top->rows().isEmpty());
        auto *chart = p->memory->findChildren<Chart *>().first();
        const QPointF at = chart->pointAt(chart->series->values.size() - 3);
        QMouseEvent move(QEvent::MouseMove, at, chart->mapToGlobal(at), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(chart, &move);
        chart->repaint();
        QCOMPARE(chart->hovered(), chart->series->values.size() - 3);
        shot("memory");
        p->collapse();
    }

    void otherPages() {
        w->showPage(3);
        QProcess dl;
        dl.start("sh", {"-c", "while :; do curl -s -o /dev/null --limit-rate 300k https://pypi.org/simple/; done"});
        QTest::qWait(5000);
        shot("network");
        QVERIFY(!page<NetworkPage>(3)->table->rows().isEmpty());
        dl.kill();
        auto *users = page<UsersPage>(4);
        w->showPage(4);
        QTest::qWait(500);
        QProcess pty;                     // a real terminal session to kill
        pty.start("script", {"-qfc", "tty > " + home.path() + "/tty; sleep 60", "/dev/null"});
        QTRY_VERIFY(collect::readFile(home.path() + "/tty").startsWith("/dev/"));
        const QString tty = collect::readFile(home.path() + "/tty").trimmed().mid(5);
        messages.clear();
        users->kill("root", tty);
        QTRY_COMPARE(pty.state(), QProcess::NotRunning);
        QTRY_VERIFY(messages.join(' ').contains("Sent hang-up"));
        for (int i : {2, 7, 10, 9}) {
            w->showPage(i);
            QTest::qWait(1200);
        }
        shot("sysinfo");
        QVERIFY(page<SysInfoPage>(9)->report().contains("Processor"));
        QVERIFY(!page<SysInfoPage>(9)->report().contains("/dev/vd"));
        QVERIFY(!page<SysInfoPage>(9)->report().contains("used of"));
        auto *logs = page<LogsPage>(8);
        w->showPage(8);
        QTest::qWait(300);
        logs->load(R"({"__CURSOR":"1","__REALTIME_TIMESTAMP":"1798340486000000","SYSLOG_IDENTIFIER":"sshd","MESSAGE":"Accepted key"})");
        logs->table->selectRow(0);
        shot("logs");
        QDir().mkpath("/var/log");
        QFile f("/var/log/elve-test.log");
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("Dec 27 10:00:00 host first: one\nDec 27 10:00:01 host second[5]: two\n");
        f.close();
        logs->activate();
        const int i = logs->source->findData("/var/log/elve-test.log");
        QVERIFY(i > 0);
        logs->source->setCurrentIndex(i);
        emit logs->source->activated(i);
        QTRY_COMPARE(logs->table->rows().size(), 2);
        QCOMPARE(logs->table->model()->index(0, 2).data().toString(), "second");   // newest first
        logs->table->selectRow(0);
        shot("logs_file");
        f.remove();
    }

    void sensors() {
        QTemporaryDir sys;
        const auto put = [&](const QString &path, const QByteArray &text) {
            QDir().mkpath(QFileInfo(sys.path() + path).path());
            QFile f(sys.path() + path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(text);
        };
        put("/class/hwmon/hwmon0/name", "nvme\n");
        put("/class/hwmon/hwmon0/device/model", "Fast SSD\n");
        put("/class/hwmon/hwmon0/temp1_input", "41850\n");
        put("/class/hwmon/hwmon0/temp1_label", "Composite\n");
        put("/class/hwmon/hwmon0/temp1_max", "65261850\n");
        put("/class/hwmon/hwmon0/temp1_crit", "84850\n");
        put("/class/thermal/thermal_zone0/type", "nvme\n");
        put("/class/thermal/thermal_zone0/temp", "41850\n");
        put("/class/thermal/thermal_zone1/type", "x86_pkg_temp\n");
        put("/class/thermal/thermal_zone1/temp", "69100\n");
        const auto rows = collect::sensors(sys.path());
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows[0]["device"].toString(), "NVMe drive");
        QCOMPARE(rows[0]["model"].toString(), "Fast SSD");
        QCOMPARE(rows[0]["sensor"].toString(), "Composite");
        QCOMPARE(rows[0]["temp"].toDouble(), 41.85);
        QVERIFY(!rows[0].contains("high"));
        QCOMPARE(rows[0]["crit"].toDouble(), 84.85);
        QCOMPARE(rows[1]["temp"].toDouble(), 69.1);
    }

    void topCards() {
        auto *p = page<PerformancePage>(1);
        const auto stats = w->findChildren<QFrame *>("stat");
        QCOMPARE(stats.size(), 7);
        const QStringList graphs{"cpu", "gpu", "memory", "disk", "diskio", "network", "temp"};
        for (int i = 0; i < stats.size(); ++i) {
            w->showPage(0);
            QTest::mouseClick(stats[i], Qt::LeftButton);
            QCOMPARE(p->expanded, graphs[i]);
            QTest::qWait(50);
            if (graphs[i] == "network") shot("card_network");
        }
        p->collapse();
    }

    void accentDefault() {
        QCOMPARE(Settings().accent, "#d28616");
        QVERIFY(!Settings().keepMonitoring);
    }

    void look() {
        QCOMPARE(Settings().theme, "dark");
        auto *p = page<ProcessesPage>(0);
        w->showPage(0);
        p->tick();
        QVERIFY(p->table->isColumnHidden(4));                 // nothing is limited
        // moving the pointer over a list must not redraw it: a list of its own, so no refresh interferes
        struct Paints : QObject {
            int n = 0;
            bool eventFilter(QObject *, QEvent *e) override { n += e->type() == QEvent::Paint; return false; }
        } paints;
        Table list({{"Name", "name", {}, {}, {}}}, "name", 0, Qt::AscendingOrder, {300});
        QVector<QVariantMap> rows;
        for (int i = 0; i < 20; ++i) rows << QVariantMap{{"name", QString("row %1").arg(i, 2)}};
        list.setRows(rows);
        list.resize(400, 500);
        list.show();
        QVERIFY(QTest::qWaitForWindowExposed(&list));
        const auto over = [&](int row) { return list.viewport()->mapToGlobal(QPoint(100, list.rowViewportPosition(row) + 10)); };
        for (const char *theme : {"dark", "light", "dark"}) {       // a restyle must not switch hovering back on
            w->ctx.settings.theme = theme;
            theme::apply(w->ctx.settings);
            QCursor::setPos(over(1));
            QTest::qWait(300);
            list.viewport()->installEventFilter(&paints);
            paints.n = 0;
            for (int row = 2; row < 12; ++row) {
                QCursor::setPos(over(row));
                QTest::qWait(30);
            }
            list.viewport()->removeEventFilter(&paints);
            qInfo() << theme << "repaints while moving:" << paints.n;
            QCOMPARE(paints.n, 0);
        }
        // control: with hovering switched on the same moves do repaint, so the zeros above mean something
        list.viewport()->setAttribute(Qt::WA_Hover, true);
        QCursor::setPos(over(1));
        QTest::qWait(300);
        list.viewport()->installEventFilter(&paints);
        paints.n = 0;
        for (int row = 2; row < 12; ++row) {
            QCursor::setPos(over(row));
            QTest::qWait(30);
        }
        list.viewport()->removeEventFilter(&paints);
        qInfo() << "control repaints:" << paints.n;
        QVERIFY(paints.n > 0);
        list.close();
        auto *search = p->findChild<QLineEdit *>();
        QVERIFY(search->isClearButtonEnabled());
        search->setText("kworker");
        QTest::qWait(600);                  // the clear button fades in
        shot("search_clear");
        search->clear();
        auto *logs = page<LogsPage>(8);
        w->showPage(8);
        logs->load(R"({"__CURSOR":"1","__REALTIME_TIMESTAMP":"1798340486000000","SYSLOG_IDENTIFIER":"sshd","MESSAGE":"ok"})");
        QCOMPARE(logs->table->model()->index(0, 2).data(Qt::ForegroundRole).value<QColor>(), QColor("#00e0a4"));
        shot("logs_colour");
        auto *services = page<ServicesPage>(7);
        w->showPage(7);
        QTest::qWait(500);
        auto *table = services->findChild<QTableView *>();
        static_cast<Table *>(table)->setRows({
            {{"name", "a.service"}, {"active", "active"}, {"sub", "running"}, {"boot", "enabled"}},
            {{"name", "b.service"}, {"active", "failed"}, {"sub", "failed"}, {"boot", "disabled"}},
            {{"name", "c.service"}, {"active", "inactive"}, {"sub", "dead"}, {"boot", "masked"}}});
        QCOMPARE(table->model()->index(0, 1).data(Qt::ForegroundRole).value<QColor>(), QColor("#3ddc84"));
        QCOMPARE(table->model()->index(1, 1).data(Qt::ForegroundRole).value<QColor>(), QColor("#ff5c5c"));
        shot("services_colour");
    }

    // real firewall rule and sockets, against a server in its own network namespace
    void block() {
        if (geteuid() || !qEnvironmentVariableIsSet("NETTEST")) QSKIP("set NETTEST (needs root)");
        const auto sh = [](const QString &c) { return QProcess::execute("sh", {"-c", c}); };
        QCOMPARE(sh("ip netns add elvet && ip link add elvet0 type veth peer name elvet1 && ip link set elvet1 netns elvet "
                    "&& ip addr add 10.77.1.1/24 dev elvet0 && ip link set elvet0 up && ip netns exec elvet sh -c "
                    "'ip addr add 10.77.1.2/24 dev elvet1; ip link set elvet1 up'"), 0);
        QProcess server, client;
        server.start("ip", {"netns", "exec", "elvet", "python3", "-I", "-c",
            "import socket,threading\ns=socket.socket(); s.bind(('10.77.1.2',8099)); s.listen()\n"
            "def h(c):\n  try:\n    while True:\n      d=c.recv(1)\n      if not d: break\n      c.sendall(d)\n"
            "  except OSError: pass\n"
            "while True:\n  c,_=s.accept(); threading.Thread(target=h,args=(c,),daemon=True).start()\n"});
        QTest::qWait(1000);
        // holds one connection open, and makes a new one on each request
        client.start("python3", {"-I", "-u", "-c",
            "import socket,sys\nA=('10.77.1.2',8099)\nold=socket.create_connection(A,1)\nprint('ready')\n"
            "for line in sys.stdin:\n  try:\n    if line.strip()=='old': old.sendall(b'o'); assert old.recv(1)\n"
            "    else:\n      s=socket.create_connection(A,1); s.sendall(b'n'); assert s.recv(1); s.close()\n"
            "    print('ok')\n  except Exception as e: print('fail')\n"});
        const auto read = [&] {
            for (int i = 0; i < 100 && !client.canReadLine(); ++i) QTest::qWait(50);
            return client.readLine().trimmed();
        };
        const auto ask = [&](const char *what) { client.write(QByteArray(what) + "\n"); return read(); };
        QCOMPARE(read(), QByteArray("ready"));
        QCOMPARE(ask("old"), QByteArray("ok"));

        auto *p = page<NetworkPage>(3);
        const QString before = collect::cgroupOf(int(client.processId()));
        const QList<int> pids = collect::appProcesses({int(client.processId())});
        QCOMPARE(pids, QList<int>{int(client.processId())});      // other python programs stay out
        Result res{-2, {}, {}};
        const auto done = [&](const Result &r) { res = r; };
        p->block("elve test.app", pids, done);
        QTRY_VERIFY(res.code != -2);
        QVERIFY2(res.code == 0, qPrintable(res.err));
        QCOMPARE(collect::blocks(p->cgroupRoot).size(), 1);
        QCOMPARE(ask("old"), QByteArray("fail"));                 // the open connection was closed
        QCOMPARE(ask("new"), QByteArray("fail"));                 // and new ones are dropped
        QCOMPARE(sh("iptables -C OUTPUT ! -o lo -m cgroup --path no-internet -j DROP"), 0);
        // a CPU limit must not lift the block
        Result limit{-2, {}, {}};
        page<ProcessesPage>(0)->applyLimit(int(client.processId()), 20, [&](const Result &r) { limit = r; });
        QCOMPARE(limit.code, 1);
        w->showPage(3);
        QTest::qWait(300);
        shot("blocked");

        res.code = -2;
        p->unblock("app-elve_test_app", done);
        QTRY_VERIFY(res.code != -2);
        QVERIFY2(res.code == 0, qPrintable(res.err));
        QCOMPARE(ask("new"), QByteArray("ok"));
        QCOMPARE(collect::cgroupOf(int(client.processId())), before);
        QVERIFY(!QDir(p->cgroupRoot + "/no-internet").exists());
        QVERIFY(sh("iptables -C OUTPUT ! -o lo -m cgroup --path no-internet -j DROP 2>/dev/null") != 0);
        client.closeWriteChannel();
        client.waitForFinished();

        // kill one connection, as the menu does
        client.start("python3", {"-I", "-u", "-c",
            "import socket,sys\ns=socket.create_connection(('10.77.1.2',8099),1)\nprint('ready')\n"
            "for line in sys.stdin:\n  try:\n    s.sendall(b'o'); assert s.recv(1); print('ok')\n"
            "  except Exception: print('fail')\n"});
        QCOMPARE(read(), QByteArray("ready"));
        w->showPage(3);
        QVariantMap row;
        const auto find = [&] {
            for (const auto &r : p->table->rows())
                if (r["ip"] == "10.77.1.2") row = r;
            return !row.isEmpty();
        };
        QTRY_VERIFY(find());
        QVERIFY(row["pids"].toList().contains(int(client.processId())));
        // the right-click menu: Copy IP
        for (int i = 0; i < p->table->model()->rowCount(); ++i) {
            const QModelIndex at = p->table->model()->index(i, 0);
            if (at.data().toString() != "10.77.1.2") continue;
            QStringList entries;
            QTimer::singleShot(300, this, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu) return;
                menu->grab().save(shots + "/network_menu.png");
                for (QAction *a : menu->actions()) {
                    entries << a->text();
                    if (a->text() == "Copy IP") a->trigger();
                }
                menu->close();
            });
            emit p->table->customContextMenuRequested(p->table->visualRect(at).center());
            QCOMPARE(QGuiApplication::clipboard()->text(), "10.77.1.2");
            QVERIFY(entries.contains("Kill Connection"));
            QVERIFY(entries.join('|').contains("Block Network for python3"));
            break;
        }
        res.code = -2;
        p->killConnection(row, done);
        QTRY_VERIFY(res.code != -2);
        QVERIFY2(res.code == 0, qPrintable(res.err));
        QCOMPARE(ask("old"), QByteArray("fail"));
        client.kill();
        client.waitForFinished();
        server.kill();
        server.waitForFinished();
        sh("ip netns del elvet; ip link del elvet0 2>/dev/null");
    }

    void multiKill() {
        QProcess a, b, c;
        for (QProcess *p : {&a, &b, &c}) {
            p->start("sleep", {"60"});
            QVERIFY(p->waitForStarted());
        }
        w->showPage(0);
        auto *page0 = page<ProcessesPage>(0);
        Table *table = page0->table;
        page0->findChild<QLineEdit *>()->setText("sleep");
        page0->tick();
        const auto rowOf = [&](const QProcess &p) {
            for (int i = 0; i < table->model()->rowCount(); ++i)
                if (table->model()->index(i, 0).data().toLongLong() == p.processId()) return i;
            return -1;
        };
        const auto click = [&](const QProcess &p, Qt::KeyboardModifiers keys) {
            const QPoint at = table->visualRect(table->model()->index(rowOf(p), 1)).center();
            QTest::mouseClick(table->viewport(), Qt::LeftButton, keys, at);
        };
        QVERIFY(rowOf(a) >= 0 && rowOf(b) >= 0 && rowOf(c) >= 0);
        click(a, Qt::NoModifier);
        QCOMPARE(page0->killButton->text(), "Kill Selected Process");
        click(b, Qt::ControlModifier);
        QCOMPARE(table->selected().size(), 2);
        QCOMPARE(page0->killButton->text(), "Kill 2 Processes");
        QVERIFY(page0->killButton->sizeHint().width() <= page0->killButton->minimumWidth());
        page0->tick();                                        // a refresh keeps them all
        page0->tick();
        QCOMPARE(table->selected().size(), 2);
        click(b, Qt::ControlModifier);                        // Ctrl again takes one out
        QCOMPARE(table->selected().size(), 1);
        click(b, Qt::ControlModifier);
        shot("multi_select");
        QTest::mouseClick(page0->killButton, Qt::LeftButton);
        QTRY_COMPARE(a.state(), QProcess::NotRunning);
        QTRY_COMPARE(b.state(), QProcess::NotRunning);
        QCOMPARE(c.state(), QProcess::Running);               // not selected
        c.kill();
        c.waitForFinished();
        page0->findChild<QLineEdit *>()->clear();
    }

    void graphGrid() {
        w->showPage(1);
        auto *perf = page<PerformancePage>(1);
        perf->collapse();
        const QStringList order{"CPU Usage", "Memory Usage", "GPU Usage", "Disk Read", "Disk Write", "Temperature",
                                "Network Download", "Network Upload", "Disk Usage"};
        QCOMPARE(perf->charts.size(), 9);
        for (const QSize &size : {QSize(1200, 800), QSize(1000, 600)}) {
            w->resize(size);
            QTest::qWait(200);
            for (int i = 0; i < 9; ++i) {
                QCOMPARE(perf->charts[i]->title, order[i]);
                QCOMPARE(perf->charts[i]->y(), perf->charts[i / 3 * 3]->y());        // same row
                QCOMPARE(perf->charts[i]->x(), perf->charts[i % 3]->x());            // same column
            }
            shot(size.width() > 1100 ? "grid" : "grid_small");
        }
    }

    void startup() {
        auto *p = page<StartupPage>(5);
        w->showPage(5);
        QDir().mkpath(home.path() + "/autostart");
        std::unique_ptr<QDialog> d(p->addDialog());
        d->show();
        d->findChild<QTabWidget *>()->setCurrentIndex(1);
        d->findChild<QLineEdit *>("name")->setText("My tool");
        d->findChild<QLineEdit *>("command")->setText("/usr/bin/env \"a b\" --x");
        d->grab().save(shots + "/startup_dialog.png");
        d->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
        const auto e = collect::desktopEntry(collect::readFile(home.path() + "/autostart/My_tool.desktop"));
        QCOMPARE(e["Name"], "My tool");
        QCOMPARE(e["Exec"], "/usr/bin/env \"a b\" --x");
        QCOMPARE(p->table->rows().size(), 1);
        shot("startup");
    }

    void cron() {
        if (QStandardPaths::findExecutable("crontab").isEmpty()) QSKIP("no crontab");
        if (QProcess::execute("crontab", {"-l"}) == 0) QSKIP("this user already has a crontab; not touching it");
        QProcess set;
        set.start("crontab", {"-"});
        set.write("# keep me\nMAILTO=a\n0 1 * * * /bin/true\n@reboot /bin/echo hi\n");
        set.closeWriteChannel();
        QVERIFY(set.waitForFinished());
        auto *p = page<CronPage>(6);
        w->showPage(6);
        QTRY_COMPARE(p->table->rows().size(), 2);
        p->table->selectRow(0);
        p->removeSelected(false);
        QTRY_COMPARE(p->table->rows().size(), 1);
        QProcess get;
        get.start("crontab", {"-l"});
        QVERIFY(get.waitForFinished());
        QCOMPARE(get.readAllStandardOutput(), QByteArray("# keep me\nMAILTO=a\n@reboot /bin/echo hi\n"));
        QProcess::execute("crontab", {"-r"});
    }

    void limits() {
        const QString root = qEnvironmentVariable("CGROUP_ROOT", "/sys/fs/cgroup");
        if (geteuid() || !collect::readFile(root + "/cgroup.controllers").contains("cpu")) QSKIP("no cgroup v2");
        auto *p = page<ProcessesPage>(0);
        w->ctx.cgroupRoot = root;
        QProcess busy;
        busy.start("sh", {"-c", "while :; do :; done"});
        QVERIFY(busy.waitForStarted());
        const int pid = int(busy.processId());
        const QString before = collect::cgroupOf(pid);
        Result res{-2, {}, {}};
        p->applyLimit(pid, 20, [&](const Result &r) { res = r; });
        QTRY_VERIFY(res.code != -2);
        QVERIFY2(res.code == 0, qPrintable(res.err));
        QCOMPARE(collect::limits(root).size(), 1);
        QCOMPARE(collect::limits(root)[0].percent, 20);
        w->showPage(0);
        QTest::qWait(5000);
        for (const auto &row : p->table->rows())
            if (row["pid"].toInt() == pid) {
                QCOMPARE(row["limit"].toInt(), 20);
                qInfo("limited process uses %.0f%% CPU", row["cpu"].toDouble());
                QVERIFY(row["cpu"].toDouble() < 35);
            }
        shot("limited");
        res.code = -2;
        p->removeLimit("elve_" + QString::number(pid), [&](const Result &r) { res = r; });
        QTRY_VERIFY(res.code != -2);
        QVERIFY2(res.code == 0, qPrintable(res.err));
        QVERIFY(collect::limits(root).isEmpty());
        QCOMPARE(collect::cgroupOf(pid), before);
        busy.kill();
        busy.waitForFinished();
    }

    // hosts without the v2 cpu controller: real cgroup moves, plain directory for the cpu.max write
    void limitsUndo() {
        const QString root = qEnvironmentVariable("CGROUP2_ROOT");
        if (root.isEmpty() || geteuid()) QSKIP("set CGROUP2_ROOT");
        auto *p = page<ProcessesPage>(0);
        QProcess busy;
        busy.start("sleep", {"30"});
        QVERIFY(busy.waitForStarted());
        const int pid = int(busy.processId());
        const QString before = collect::cgroupOf(pid), group = "elve_" + QString::number(pid);

        QTemporaryDir fake;
        w->ctx.cgroupRoot = fake.path();
        Result res{-2, {}, {}};
        p->applyLimit(pid, 20, [&](const Result &r) { res = r; });
        QTRY_VERIFY(res.code != -2);
        QCOMPARE(res.code, 0);
        QCOMPARE(collect::readFile(fake.path() + "/" + group + "/cpu.max"), "20000 100000\n");
        QCOMPARE(collect::limits(fake.path())[0].percent, 20);
        p->tick();
        QVERIFY(!p->table->isColumnHidden(4));      // the column appears with the first limit
        w->ctx.cgroupRoot = "/nonexistent";
        p->tick();
        QVERIFY(p->table->isColumnHidden(4));       // and goes with the last one
        w->ctx.cgroupRoot = fake.path();

        QVERIFY(QDir().mkpath(root + "/" + group));       // the real thing, without cpu.max
        QFile procs(root + "/" + group + "/cgroup.procs");
        QVERIFY(procs.open(QIODevice::WriteOnly));
        procs.write(QByteArray::number(pid));
        procs.close();
        QVERIFY(collect::cgroupOf(pid).endsWith(group));
        QCOMPARE(collect::limits(root)[0].pids, QList<int>{pid});
        w->ctx.cgroupRoot = root;
        res.code = -2;
        p->removeLimit(group, [&](const Result &r) { res = r; });
        QTRY_VERIFY(res.code != -2);
        QVERIFY2(res.code == 0, qPrintable(res.err));
        QVERIFY(!QDir(root + "/" + group).exists());
        QCOMPARE(collect::cgroupOf(pid), before);
        w->ctx.cgroupRoot = "/sys/fs/cgroup";
        busy.kill();
        busy.waitForFinished();
    }

    void settings() {
        w->showPage(11);
        auto *s = page<SettingsPage>(11);
        auto *themes = s->findChild<QComboBox *>("theme");
        for (const auto &t : theme::list()) {
            themes->setCurrentIndex(themes->findData(t.first));
            QTest::qWait(200);
            QCOMPARE(Settings::load().theme, t.first);
            if (t.first == "light") {
                QVERIFY(!theme::isDark());
                shot("light_settings");
                w->showPage(1);
                QTest::qWait(200);
                shot("light_performance");
                w->showPage(11);
            }
        }
        themes->setCurrentIndex(themes->findData("dark"));
        s->setAccent("#3794d1");
        s->findChild<QSlider *>("UI brightness")->setValue(130);
        s->findChild<QSlider *>("Transparency")->setValue(45);
        QTest::qWait(300);
        const Settings saved = Settings::load();
        QCOMPARE(saved.accent, "#3794d1");
        QCOMPARE(saved.brightness, 130);
        QCOMPARE(saved.transparency, 45);
        shot("settings_changed");
        QCOMPARE(w->grab().toImage().pixelColor(w->width() - 3, w->height() - 3).alpha(), 140);
        s->findChild<QSlider *>("UI brightness")->setValue(100);
        s->findChild<QSlider *>("Transparency")->setValue(0);
        s->setAccent("#d28616");
        QTest::qWait(300);
        shot("settings");
        QMenu menu;
        menu.addAction("Kill Process");
        menu.addSeparator();
        menu.addAction("Limit CPU…");
        menu.popup(w->mapToGlobal(QPoint(300, 300)));
        QTest::qWait(100);
        QVERIFY(menu.testAttribute(Qt::WA_TranslucentBackground));
        menu.grab().save(shots + "/menu.png");
        QCOMPARE(menu.grab().toImage().pixelColor(0, 0).alpha(), 0);   // rounded corner
    }

    void minimize() {
        w->showPage(1);
        QTest::qWait(2500);
        const auto count = [this] { return w->ctx.data.history["cpu"].times.last(); };
        w->showMinimized();
        QTRY_VERIFY(w->paused());
        const qint64 at = count();
        QTest::qWait(5000);
        QCOMPARE(count(), at);
        QVERIFY(!w->sampling());
        w->showNormal();
        QTRY_VERIFY(!w->paused());
        QTRY_VERIFY(count() > at);
    }

    void keepMonitoring() {
        w->showPage(11);
        auto *s = page<SettingsPage>(11);
        s->findChild<QCheckBox *>("keep")->setChecked(true);
        auto *interval = s->findChild<QComboBox *>("interval");
        interval->setCurrentIndex(interval->findData(1));
        QCOMPARE(Settings::load().interval, 1);
        QVERIFY(Settings::load().keepMonitoring);
        shot("settings_monitoring");
        QTest::qWait(1500);
        w->showMinimized();
        QTRY_VERIFY(w->paused());
        const qint64 at = w->ctx.data.history["cpu"].times.last();
        QTest::qWait(3000);
        QVERIFY(w->sampling());
        QVERIFY(w->ctx.data.history["cpu"].times.last() > at);
        w->showNormal();
        QTRY_VERIFY(!w->paused());
        s->findChild<QCheckBox *>("keep")->setChecked(false);
    }

    void remembered() {
        w->showPage(4);
        w->resize(1111, 701);
        QTRY_COMPARE(Settings::load().tab, 4);
        // another copy changes a preference; moving around in this one must not undo it
        Settings other = Settings::load();
        other.theme = "nord";
        QVERIFY(other.save());
        w->showPage(1);
        w->showPage(4);
        QTest::qWait(900);
        QCOMPARE(Settings::load().theme, "nord");
        QTRY_COMPARE(Settings::load().width, 1111);
        QCOMPARE(Settings::load().height, 701);
        // a folder that cannot be written is reported, not ignored
        const QByteArray old = qgetenv("XDG_CONFIG_HOME");
        qputenv("XDG_CONFIG_HOME", "/proc/nowhere");
        QVERIFY(!Settings().save());
        QVERIFY(Settings::saveError().contains("/proc/nowhere"));
        qputenv("XDG_CONFIG_HOME", old);
        QVERIFY(Settings().save());
    }

    void cleanupTestCase() { delete w; }
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setStyle(new theme::Style);
    Tests t;
    return QTest::qExec(&t, argc, argv);
}
#include "tests.moc"
