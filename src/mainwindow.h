#pragma once
#include <QMainWindow>
#include <QTimer>
#include "pages.h"

class QListWidget;
class QStackedWidget;

class MainWindow : public QMainWindow {
public:
    MainWindow();
    Context ctx;
    QList<Page *> pages;
    bool paused() const { return paused_; }
    bool sampling() const { return timer_.isActive(); }
    void showPage(int index);
    void openGraph(const QString &key);       // the Performance graph behind a top card
    Blur *blur() const { return blur_; }
    QHash<QString, QPair<QLabel *, QLabel *>> cards;
protected:
    void changeEvent(QEvent *) override;
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    void closeEvent(QCloseEvent *) override;
    bool eventFilter(QObject *, QEvent *) override;
    void resizeEvent(QResizeEvent *) override;
private:
    void sample();
    void tick();
    void updatePaused();
    void settingsChanged();
    QTimer timer_;
    QListWidget *sidebar_;
    QStackedWidget *stack_;
    Blur *blur_ = nullptr;
    bool paused_ = true, filtered_ = false;
    QTimer themeDelay_, saveDelay_;
};
