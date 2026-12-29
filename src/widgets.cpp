#include "widgets.h"
#include "theme.h"

#include <QDateTime>
#include <QGridLayout>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QSet>

QString fmtBytes(double n) {
    static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    int u = 0;
    while (n >= 1024 && u < 4) {
        n /= 1024;
        ++u;
    }
    return QString::number(n, 'f', u ? 1 : 0) + " " + units[u];
}
QString fmtRate(const QVariant &v) { return fmtBytes(v.toDouble()) + "/s"; }
QString fmtPercent(const QVariant &v) { return QString::number(v.toDouble(), 'f', 1) + "%"; }

void Series::push(double v) {
    values << v;
    times << QDateTime::currentMSecsSinceEpoch();
    if (values.size() > Points) {
        values.removeFirst();
        times.removeFirst();
    }
}

// ---------------------------------------------------------------- chart
Chart::Chart(const QString &title, const Series *series, const QColor &color, const QString &unit,
             double maximum, bool clickable, int minHeight)
    : title(title), unit(unit), series(series), color_(color), maximum_(maximum), clickable_(clickable) {
    setMinimumSize(170, minHeight);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    if (clickable) setCursor(Qt::PointingHandCursor);
}

QRectF Chart::plot() const { return QRectF(50, 36, width() - 64, height() - 58); }

double Chart::top() const {
    if (maximum_ > 0) return maximum_;
    double m = 1;
    for (double v : series->values) m = qMax(m, v);
    return m * 1.15;
}

QPointF Chart::pointAt(int i) const {
    const QRectF r = plot();
    const double step = r.width() / (Series::Points - 1);
    // newest sample sits at the right edge
    const double x = r.right() - (series->values.size() - 1 - i) * step;
    return {x, r.bottom() - qMin(series->values[i] / top(), 1.0) * r.height()};
}

void Chart::pick() {
    hover_ = -1;
    if (mouseX_ < 0 || series->values.isEmpty()) return;
    const QRectF r = plot();
    const double step = r.width() / (Series::Points - 1);
    const int i = series->values.size() - 1 - qRound((r.right() - mouseX_) / step);
    if (i >= 0 && i < series->values.size()) hover_ = i;
}

void Chart::paintEvent(QPaintEvent *) {
    pick();     // the data moves under a still cursor
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    g.setPen(theme::line());
    g.setBrush(QColor(127, 127, 127, 16));
    g.drawRoundedRect(QRectF(rect()).adjusted(.5, .5, -.5, -.5), 12, 12);

    QFont f = font();
    f.setBold(true);
    g.setFont(f);
    g.setPen(theme::text());
    const QString now = series->values.isEmpty() ? QString() : "   " + QString::number(series->last(), 'f', 1) + " " + unit;
    g.drawText(QRectF(14, 9, width() - 24, 20), Qt::AlignLeft, title + now);

    f.setBold(false);
    f.setPixelSize(11);
    g.setFont(f);
    const QRectF r = plot();
    const double max = top();
    for (int i = 0; i <= 4; ++i) {
        const double y = r.top() + r.height() * i / 4;
        g.setPen(QPen(theme::line(), 1));
        g.drawLine(QPointF(r.left(), y), QPointF(r.right(), y));
        g.setPen(theme::muted());
        const double v = max * (4 - i) / 4;
        g.drawText(QRectF(2, y - 8, 42, 16), Qt::AlignRight | Qt::AlignVCenter, QString::number(v, 'f', max >= 10 ? 0 : 1));
    }
    const int span = Series::Points * Series::interval;
    g.drawText(QRectF(r.left(), r.bottom() + 3, 80, 16), Qt::AlignLeft,
               span < 120 ? QString("%1 s ago").arg(span) : QString("%1 min ago").arg(span / 60));
    g.drawText(QRectF(r.right() - 80, r.bottom() + 3, 80, 16), Qt::AlignRight, "now");

    const int n = series->values.size();
    if (n > 1) {
        QPainterPath path(pointAt(0));
        for (int i = 1; i < n; ++i) path.lineTo(pointAt(i));
        QPainterPath area = path;
        area.lineTo(pointAt(n - 1).x(), r.bottom());
        area.lineTo(pointAt(0).x(), r.bottom());
        QColor fill = color_;
        fill.setAlpha(55);
        g.fillPath(area, fill);
        g.setBrush(Qt::NoBrush);
        g.setPen(QPen(color_, 2.4));
        g.drawPath(path);
    }
    if (hover_ < 0) return;
    // crosshair, dot and label are part of the chart, so nothing can be left behind on screen
    const QPointF p = pointAt(hover_);
    g.setPen(QPen(theme::muted(), 1, Qt::DashLine));
    g.drawLine(QPointF(p.x(), r.top()), QPointF(p.x(), r.bottom()));
    g.drawLine(QPointF(r.left(), p.y()), QPointF(r.right(), p.y()));
    g.setPen(QPen(theme::background(), 2));
    g.setBrush(color_);
    g.drawEllipse(p, 5, 5);
    const QString label = QString("%1 %2  ·  %3").arg(series->values[hover_], 0, 'f', unit == "°C" ? 1 : 2).arg(unit,
        QDateTime::fromMSecsSinceEpoch(series->times[hover_]).toString("HH:mm:ss"));
    const double w = g.fontMetrics().horizontalAdvance(label) + 16;
    double x = p.x() + 10;
    if (x + w > width() - 6) x = p.x() - 10 - w;
    const QRectF box(x, qBound(r.top(), p.y() - 30, r.bottom() - 22), w, 22);
    g.setPen(theme::line());
    g.setBrush(theme::background());
    g.drawRoundedRect(box, 6, 6);
    g.setPen(theme::text());
    g.drawText(box, Qt::AlignCenter, label);
}

void Chart::mouseMoveEvent(QMouseEvent *e) {
    mouseX_ = e->position().x();
    update();
}

void Chart::leaveEvent(QEvent *) {
    mouseX_ = -1;
    update();
}

void Chart::mouseReleaseEvent(QMouseEvent *e) {
    if (clickable_ && e->button() == Qt::LeftButton && rect().contains(e->position().toPoint())) emit clicked();
}

// ---------------------------------------------------------------- split bar
SplitBar::SplitBar() { setFixedHeight(44); }

void SplitBar::setParts(const QVector<Part> &parts) {
    parts_ = parts;
    update();
}

void SplitBar::paintEvent(QPaintEvent *) {
    double total = 0;
    for (const Part &p : parts_) total += p.value;
    if (total <= 0) return;
    QPainter g(this);
    g.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(0, 0, width(), 16), 8, 8);
    g.save();
    g.setClipPath(clip);
    double x = 0;
    for (const Part &p : parts_) {
        const double w = width() * p.value / total;
        g.fillRect(QRectF(x, 0, w, 16), p.color);
        x += w;
    }
    g.restore();
    x = 0;
    for (const Part &p : parts_) {
        g.setPen(Qt::NoPen);
        g.setBrush(p.color);
        g.drawEllipse(QRectF(x, 27, 9, 9));
        const QString text = p.name + " " + fmtBytes(p.value);
        g.setPen(theme::text());
        g.drawText(QPointF(x + 14, 36), text);
        x += 32 + g.fontMetrics().horizontalAdvance(text);
    }
}

// ---------------------------------------------------------------- table
QVariant Model::headerData(int s, Qt::Orientation o, int role) const {
    if (o == Qt::Horizontal && role == Qt::DisplayRole) return columns[s].title;
    return {};
}

QVariant Model::data(const QModelIndex &i, int role) const {
    const QVariantMap &row = rows[i.row()];
    const Column &col = columns[i.column()];
    const QVariant v = row.value(col.key);
    if (role == Qt::DisplayRole) {
        if (!v.isValid()) return QStringLiteral("—");
        return col.format ? col.format(v) : v.toString();
    }
    if (role == Qt::UserRole) {          // sort key
        if (!v.isValid()) return -1.0;
        if (v.typeId() == QMetaType::QString) return v.toString().toLower();
        return v.toDouble();
    }
    if (role == Qt::BackgroundRole && col.background && v.isValid()) return col.background(v);
    if (role == Qt::ForegroundRole && col.foreground && v.isValid()) return col.foreground(v);
    if (role == Qt::ToolTipRole && !col.tipKey.isEmpty()) return row.value(col.tipKey).toString();
    return {};
}

Table::Table(const QVector<Column> &columns, const QString &key, int sort, Qt::SortOrder order,
             const QVector<int> &widths) : key_(key) {
    model_.columns = columns;
    proxy_.setSourceModel(&model_);
    proxy_.setSortRole(Qt::UserRole);
    proxy_.setFilterKeyColumn(-1);
    proxy_.setFilterCaseSensitivity(Qt::CaseInsensitive);
    setModel(&proxy_);
    setSortingEnabled(true);
    sortByColumn(sort, order);
    viewport()->setAttribute(Qt::WA_Hover, false);      // no repaints while the pointer moves over a list
    setSelectionBehavior(SelectRows);
    setSelectionMode(SingleSelection);
    setEditTriggers(NoEditTriggers);
    setShowGrid(false);
    setWordWrap(false);
    setVerticalScrollMode(ScrollPerPixel);
    setHorizontalScrollMode(ScrollPerPixel);
    verticalHeader()->hide();
    verticalHeader()->setDefaultSectionSize(27);
    horizontalHeader()->setStretchLastSection(true);
    horizontalHeader()->setHighlightSections(false);
    horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (int i = 0; i < widths.size(); ++i) setColumnWidth(i, widths[i]);
}

QVariantMap Table::current() const {
    const auto sel = selectionModel()->selectedRows();
    return sel.isEmpty() ? QVariantMap() : model_.rows[proxy_.mapToSource(sel.first()).row()];
}

collect::Rows Table::selected() const {
    collect::Rows out;
    for (const QModelIndex &i : selectionModel()->selectedRows()) out << model_.rows[proxy_.mapToSource(i).row()];
    return out;
}

// The row under the mouse. A click outside the selection moves the selection there.
QVariantMap Table::rowAt(const QPoint &pos) {
    const QModelIndex i = indexAt(pos);
    if (!i.isValid()) return {};
    if (!selectionModel()->isRowSelected(i.row(), {}))
        selectionModel()->setCurrentIndex(i, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    return model_.rows[proxy_.mapToSource(i).row()];
}

void Table::setRows(const collect::Rows &rows) {
    QSet<QString> keep;
    for (const QVariantMap &r : selected()) keep << r.value(key_).toString();
    const QModelIndex old = currentIndex();
    const QString at = old.isValid() ? model_.rows[proxy_.mapToSource(old).row()].value(key_).toString() : QString();
    const int scroll = verticalScrollBar()->value();
    model_.reset(rows);
    // not selectRow(): while Ctrl is held down it would toggle instead of select
    QItemSelection again;
    QModelIndex now;
    for (int i = 0; i < proxy_.rowCount(); ++i) {
        const QModelIndex index = proxy_.index(i, 0);
        const QString key = model_.rows[proxy_.mapToSource(index).row()].value(key_).toString();
        if (keep.contains(key)) again.select(index, index);
        if (key == at) now = index;
    }
    if (now.isValid()) selectionModel()->setCurrentIndex(now, QItemSelectionModel::NoUpdate);   // for Shift+click
    if (!again.isEmpty())
        selectionModel()->select(again, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    verticalScrollBar()->setValue(scroll);
}

void Table::onSelection(std::function<void()> f) {
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, [f] { f(); });
    connect(&model_, &QAbstractItemModel::modelReset, this, [f] { f(); });
}

void Table::onMenu(std::function<void(const QVariantMap &, const QPoint &)> f) {
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this, f](const QPoint &pos) {
        const QVariantMap row = rowAt(pos);
        if (!row.isEmpty()) f(row, viewport()->mapToGlobal(pos));
    });
}

QLabel *heading(const QString &text) {
    auto *l = new QLabel(text);
    l->setObjectName("heading");
    return l;
}

QLabel *note(const QString &text) {
    auto *l = new QLabel(text);
    l->setObjectName("note");
    l->setWordWrap(true);
    return l;
}

Stats::Stats(const QStringList &names, int columns) {
    auto *grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(18);
    for (int n = 0; n < names.size(); ++n) {
        auto *cell = new QVBoxLayout;
        cell->setSpacing(0);
        cell->addWidget(note(names[n]));
        auto *value = new QLabel("—");
        value->setObjectName("statValue");
        cell->addWidget(value);
        grid->addLayout(cell, n / columns, n % columns);
        labels_[names[n]] = value;
    }
}
void Stats::set(const QString &name, const QString &value) { labels_.value(name)->setText(value); }
QString Stats::get(const QString &name) const { return labels_.value(name)->text(); }
