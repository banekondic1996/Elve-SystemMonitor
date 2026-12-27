// Charts, tables and small building blocks.
#pragma once
#include <QAbstractTableModel>
#include <QFrame>
#include <QLabel>
#include <QSortFilterProxyModel>
#include <QTableView>
#include <functional>
#include "collect.h"

QString fmtBytes(double n);
QString fmtRate(const QVariant &v);
QString fmtPercent(const QVariant &v);

struct Series {
    static constexpr int Points = 60;
    static inline int interval = 2;   // seconds between samples, for the time axis
    QVector<double> values;
    QVector<qint64> times;            // ms since epoch, for the hover label
    void push(double v);
    double last() const { return values.isEmpty() ? 0 : values.last(); }
};

class Chart : public QWidget {
    Q_OBJECT
public:
    Chart(const QString &title, const Series *series, const QColor &color, const QString &unit,
          double maximum = 0, bool clickable = false, int minHeight = 170);
    QString title, unit;
    const Series *series;
    int hovered() const { return hover_; }
    QPointF pointAt(int i) const;
signals:
    void clicked();
protected:
    void paintEvent(QPaintEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;
private:
    QRectF plot() const;
    double top() const;
    QColor color_;
    double maximum_;
    bool clickable_;
    int hover_ = -1;
    double mouseX_ = -1;
    void pick();
};

// A horizontal bar split into named parts, with a legend.
class SplitBar : public QWidget {
public:
    struct Part { QString name; double value; QColor color; };
    SplitBar();
    void setParts(const QVector<Part> &parts);
protected:
    void paintEvent(QPaintEvent *) override;
private:
    QVector<Part> parts_;
};

struct Column {
    QString title, key;
    std::function<QString(const QVariant &)> format;
    std::function<QColor(const QVariant &)> background;
    QString tipKey;
    std::function<QColor(const QVariant &)> foreground = {};
};

class Model : public QAbstractTableModel {
public:
    QVector<Column> columns;
    collect::Rows rows;
    int rowCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : rows.size(); }
    int columnCount(const QModelIndex &p = {}) const override { return p.isValid() ? 0 : columns.size(); }
    QVariant headerData(int s, Qt::Orientation o, int role) const override;
    QVariant data(const QModelIndex &i, int role) const override;
    void reset(const collect::Rows &r) { beginResetModel(); rows = r; endResetModel(); }
};

// Sortable, filterable table that keeps selection and scroll position across refreshes.
class Table : public QTableView {
public:
    Table(const QVector<Column> &columns, const QString &key, int sort, Qt::SortOrder order,
          const QVector<int> &widths = {});
    void setRows(const collect::Rows &rows);
    const collect::Rows &rows() const { return model_.rows; }
    QVariantMap current() const;
    QVariantMap rowAt(const QPoint &pos);
    void filter(const QString &text) { proxy_.setFilterFixedString(text); }
    void onSelection(std::function<void()> f);
    void onMenu(std::function<void(const QVariantMap &, const QPoint &)> f);
    int hoveredRow() const { return hoverY_ < 0 ? -1 : QTableView::rowAt(hoverY_); }
protected:
    bool viewportEvent(QEvent *) override;
private:
    Model model_;
    QSortFilterProxyModel proxy_;
    QString key_;
    int hoverY_ = -1;       // kept as a position, so it stays right across refreshes and scrolling
};

QLabel *heading(const QString &text);
QLabel *note(const QString &text = {});

// Grid of "small grey name over big value" cells.
class Stats : public QWidget {
public:
    Stats(const QStringList &names, int columns);
    void set(const QString &name, const QString &value);
    QString get(const QString &name) const;
private:
    QHash<QString, QLabel *> labels_;
};
