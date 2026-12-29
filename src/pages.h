// The tabs. Each one is refreshed only while it is visible and the window is not minimized.
#pragma once
#include <QMap>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>
#include "blur.h"
#include "collect.h"
#include "runner.h"
#include "theme.h"
#include "widgets.h"

class QComboBox;
class QDialog;
class QGridLayout;
class QLineEdit;
class QPlainTextEdit;
class QSplitter;
class QStackedWidget;

struct Data {                                  // sampled all the time (unless minimized)
    QMap<QString, Series> history;             // cpu memory swap down up temp read write
    QMap<int, Series> cores;
    double ctxtPerSec = 0;
};

struct Context {
    Settings settings = Settings::load();
    Runner runner;
    Data data;
    collect::Cpu cpu;
    collect::Processes processes;
    collect::Rate net, disk;
    collect::FdinfoGpu fdinfo;
    double nvidiaTotal = -1;
    QHash<int, collect::GpuUse> nvidiaProcs;
    QString cgroupRoot = "/sys/fs/cgroup";
    bool nvidia = false, busyTotal = false, busyProcs = false;

    Context();
    void reset();                              // so a pause is not averaged into the next sample
    void pollNvidia();
    QHash<int, collect::GpuUse> gpuPerProcess();
};

class Page : public QWidget {
public:
    Page(Context &ctx, const QString &title);
    const QString title;
    virtual void activate() {}                 // shown, or window restored
    virtual void tick() {}                     // every refresh while visible
protected:
    Context &ctx;
    QVBoxLayout *box;
};

void textDialog(QWidget *parent, const QString &title, const QString &text);
QHBoxLayout *buttonRow(const QVector<QPair<QString, std::function<void()>>> &buttons);

class ProcessesPage : public Page {
public:
    explicit ProcessesPage(Context &ctx);
    void activate() override;
    void tick() override;
    void killSelected();
    Table *table = nullptr;
    QPushButton *killButton;
    void openLocation(const QVariantMap &row);
    void applyLimit(int pid, int percent, std::function<void(const Result &)> done);
    void removeLimit(const QString &group, std::function<void(const Result &)> done);
private:
    void build();
    void menu(const QVariantMap &row, const QPoint &pos);
    void kill(const collect::Rows &rows);
    void limitDialog(const QVariantMap &row);
    void limitsDialog();
    QLineEdit *search_;
    QPushButton *limited_;
    int layout_ = -1;
};

class CpuDetail : public QWidget {
public:
    explicit CpuDetail(Context &ctx);
    void refresh();
    Stats *stats;
    Table *procs, *threads;
    void showCores(bool cores);
private:
    Context &ctx;
    collect::Threads scanner_;
    QStackedWidget *views_;
    Chart *total_;
    QWidget *grid_ = nullptr;
    QMap<int, Chart *> cores_;
    bool wantCores_ = false;
    void loadThreads();
};

class MemoryDetail : public QWidget {
public:
    explicit MemoryDetail(Context &ctx);
    void refresh();
    Stats *stats;
    SplitBar *bar;
    Table *top;
private:
    Context &ctx;
    Chart *usage_, *swap_;
};

class PerformancePage : public Page {
public:
    explicit PerformancePage(Context &ctx);
    void activate() override { tick(); }
    void tick() override;
    void expand(const QString &key);
    void collapse();
    QList<Chart *> charts;
    QString expanded;                          // key of the open chart, empty if none
    CpuDetail *cpu = nullptr;
    MemoryDetail *memory = nullptr;
private:
    QStackedWidget *stack_;
    QWidget *detail_ = nullptr;
    QVector<QPair<Chart *, QLabel *>> singles_;
};

class DiskIoPage : public Page {
public:
    explicit DiskIoPage(Context &ctx);
    void activate() override { tick(); }
    void tick() override;
private:
    Table *table_;
    QLabel *status_;
};

class NetworkPage : public Page {
public:
    explicit NetworkPage(Context &ctx);
    void activate() override;
    void tick() override;
    Table *table;
    QString cgroupRoot = collect::cgroup2Root();
    void killConnection(const QVariantMap &row, std::function<void(const Result &)> done);
    void block(const QString &app, const QList<int> &pids, std::function<void(const Result &)> done);
    void unblock(const QString &group, std::function<void(const Result &)> done);
private:
    void menu(const QVariantMap &row, const QPoint &pos);
    void blockedDialog();
    void updateBlocked();
    QPushButton *blocked_;
    collect::Connections connections_;
    QLabel *status_;
    bool busy_ = false;
};

class UsersPage : public Page {
public:
    explicit UsersPage(Context &ctx);
    void activate() override;
    void tick() override;
    void show(const QString &wOutput);
    void kill(const QString &user, const QString &tty);
    Table *table;
private:
    QLabel *status_;
    int ticks_ = 0;
};

class StartupPage : public Page {
public:
    explicit StartupPage(Context &ctx);
    void activate() override;
    Table *table;
    // writes <dir>/<name>.desktop in the selected location
    void save(const QString &name, const QString &content);
    static QString entry(const QString &name, const QStringList &argv, bool terminal);
    static void addProcess(QWidget *parent, const QVariantMap &row);
    static collect::Rows installedApps();
    QDialog *addDialog();
private:
    QComboBox *where_;
    void remove();
};

class CronPage : public Page {
public:
    explicit CronPage(Context &ctx);
    void activate() override;
    Table *table;
    void removeSelected(bool ask = true);
    static void scheduleDialog(QWidget *parent, Runner &runner, const QVariantMap &row);
private:
    QComboBox *user_;
    QStringList lines_;
    QLabel *status_;
};

class ServicesPage : public Page {
public:
    explicit ServicesPage(Context &ctx);
    void activate() override;
private:
    void loaded(const QString &units, const QString &files);
    void apply();
    void action(const QString &verb);
    Table *table_;
    QLineEdit *search_;
    QComboBox *filter_;
    QLabel *status_;
    collect::Rows rows_;
};

class LogsPage : public Page {
public:
    explicit LogsPage(Context &ctx);
    void activate() override;
    void load(const QString &json);
    void loadLines(const QString &text, const QString &path);
    QComboBox *source;
    Table *table;
    QSplitter *split;
private:
    void fillSources();
    void read(bool mayAskPassword);
    QPlainTextEdit *details_;
    QLabel *status_;
    void open();
};

class SysInfoPage : public Page {
public:
    explicit SysInfoPage(Context &ctx);
    void activate() override;
    QString report() const { return report_; }
private:
    QWidget *columns_[2];
    QString report_;
};

class SensorsPage : public Page {
public:
    explicit SensorsPage(Context &ctx);
    void activate() override { tick(); }
    void tick() override;
    Table *table;
private:
    void show();
    QLabel *status_;
    collect::Rows nvidia_;
    bool busy_ = false;
};

class SettingsPage : public Page {
    Q_OBJECT
public:
    SettingsPage(Context &ctx, Blur *blur);
    void activate() override;
    void setAccent(const QString &color);
signals:
    void changed();
private:
    Blur *blur_;
    QLabel *blurStatus_, *saveStatus_;
    QPushButton *restart_;
    int startScale_;
};
