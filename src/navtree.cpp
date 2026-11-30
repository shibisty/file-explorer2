#include "navtree.h"

#include "uiutil.h"

#include <QApplication>
#include <QHeaderView>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QTimer>

namespace {

const int kMinTextSpace = 120; // столько ширины всегда остаётся под значок и имя

class NavDelegate : public QStyledItemDelegate
{
public:
    explicit NavDelegate(NavTree *tree)
        : QStyledItemDelegate(tree)
        , m_tree(tree)
    {
    }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        QStyleOptionViewItem opt = option;
        initStyleOption(&opt, index);
        const QWidget *w = opt.widget;
        QStyle *st = w ? w->style() : QApplication::style();

        // Подложка глубины: уровни, которые уже не получают отступа
        const int rel = qMax(0, m_tree->depthOf(index) - m_tree->baseDepth());
        const int over = rel - m_tree->maxLevels();
        if (over > 0) {
            QColor tint = accentColor();
            tint.setAlpha(qMin(14 + over * 12, 90));
            p->fillRect(opt.rect, tint);
            // полоски слева: по одной на каждый «лишний» уровень (до 6)
            QColor bar = accentColor();
            bar.setAlpha(170);
            for (int k = 0; k < qMin(over, 6); ++k)
                p->fillRect(QRect(opt.rect.left() + 1 + k * 4, opt.rect.top() + 3, 2, opt.rect.height() - 6), bar);
        }

        // Фон строки (наведение, выделение) — системный
        QStyleOptionViewItem bg = opt;
        bg.text.clear();
        bg.icon = QIcon();
        st->drawPrimitive(QStyle::PE_PanelItemViewItem, &bg, p, w);

        // Стрелка раскрытия
        const QRect arrow = m_tree->arrowRect(index, opt.rect);
        if (m_tree->model()->hasChildren(index)) {
            QStyleOption br;
            br.rect = arrow;
            br.palette = opt.palette;
            br.state = QStyle::State_Children | QStyle::State_Item | (opt.state & QStyle::State_Enabled);
            if (m_tree->isExpanded(index))
                br.state |= QStyle::State_Open;
            if (opt.state & QStyle::State_MouseOver)
                br.state |= QStyle::State_MouseOver;
            st->drawPrimitive(QStyle::PE_IndicatorBranch, &br, p, w);
        }

        // Значок и имя
        const int iconSize = opt.decorationSize.height();
        QRect r(arrow.right() + 3, opt.rect.top(), opt.rect.right() - arrow.right() - 6, opt.rect.height());
        if (!opt.icon.isNull()) {
            const QRect ir(r.left(), r.top() + (r.height() - iconSize) / 2, iconSize, iconSize);
            opt.icon.paint(p, ir, Qt::AlignCenter, (opt.state & QStyle::State_Enabled) ? QIcon::Normal : QIcon::Disabled);
            r.setLeft(ir.right() + 6);
        }
        // Сплошное выделение (Fusion) — светлый текст; лёгкая подсветка (Windows 11) — обычный
        const QString base = baseStyleName().toLower();
        const bool solid = false; // подложка выделения полупрозрачная (UiScale) — текст обычный
        Q_UNUSED(base)
        const QPalette::ColorRole role = (opt.state & QStyle::State_Selected) && solid ? QPalette::HighlightedText : QPalette::Text;
        p->setPen(opt.palette.color((opt.state & QStyle::State_Enabled) ? QPalette::Normal : QPalette::Disabled, role));
        p->setFont(opt.font);
        p->drawText(r, Qt::AlignVCenter | Qt::AlignLeft, opt.fontMetrics.elidedText(opt.text, Qt::ElideRight, r.width()));
    }

private:
    NavTree *m_tree;
};

} // namespace

NavTree::NavTree(QWidget *parent)
    : QTreeView(parent)
{
    setItemDelegate(new NavDelegate(this));
    setIndentation(0);            // отступы рисует делегат
    setRootIsDecorated(false);
    setItemsExpandable(true);
    setExpandsOnDoubleClick(false); // двойной щелчок обрабатываем сами (см. ниже)
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setTextElideMode(Qt::ElideRight);
    setMouseTracking(true);
    header()->setStretchLastSection(true);
    connect(this, &QTreeView::expanded, this, [this] { updateBase(); });
    connect(this, &QTreeView::collapsed, this, [this] { updateBase(); });
}

int NavTree::indentStep() const
{
    // вдвое меньше обычного отступа стиля, но не меньше 8 px
    return qMax(8, style()->pixelMetric(QStyle::PM_TreeViewIndentation, nullptr, this) / 2);
}

int NavTree::maxLevels() const
{
    const int arrowW = qMax(12, style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, this) - 2);
    const int room = viewport()->width() - kMinTextSpace - arrowW - 4;
    return qMax(2, room / indentStep());
}

int NavTree::depthOf(const QModelIndex &index) const
{
    int d = 0;
    const QModelIndex root = rootIndex();
    for (QModelIndex i = index.parent(); i.isValid() && i != root; i = i.parent())
        ++d;
    return d;
}

int NavTree::contentX(const QModelIndex &index) const
{
    const int rel = qMax(0, depthOf(index) - m_base);
    return 4 + qMin(rel, maxLevels()) * indentStep();
}

QRect NavTree::arrowRect(const QModelIndex &index, const QRect &row) const
{
    const int arrowW = qMax(12, style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, this) - 2);
    return QRect(row.left() + contentX(index), row.top(), arrowW, row.height());
}

void NavTree::mousePressEvent(QMouseEvent *e)
{
    const QModelIndex idx = indexAt(e->position().toPoint());
    if (idx.isValid() && e->button() == Qt::LeftButton && model()->hasChildren(idx)) {
        const QRect row = visualRect(idx);
        const QRect hit = arrowRect(idx, QRect(0, row.top(), viewport()->width(), row.height())).adjusted(-3, 0, 3, 0);
        if (hit.contains(e->position().toPoint())) {
            setExpanded(idx, !isExpanded(idx)); // стрелка: раскрыть/свернуть, не переходя в папку
            e->accept();
            return;
        }
    }
    QTreeView::mousePressEvent(e);
}

void NavTree::mouseDoubleClickEvent(QMouseEvent *e)
{
    const QModelIndex idx = indexAt(e->position().toPoint());
    if (idx.isValid() && e->button() == Qt::LeftButton && model()->hasChildren(idx)) {
        setExpanded(idx, !isExpanded(idx));
        e->accept();
        return;
    }
    QTreeView::mouseDoubleClickEvent(e);
}

void NavTree::resizeEvent(QResizeEvent *e)
{
    QTreeView::resizeEvent(e);
    updateBase();
}

void NavTree::scrollContentsBy(int dx, int dy)
{
    QTreeView::scrollContentsBy(dx, dy);
    updateBase();
}

void NavTree::rowsInserted(const QModelIndex &parent, int start, int end)
{
    QTreeView::rowsInserted(parent, start, end);
    updateBase();
}

// Самый мелкий уровень среди видимых строк становится «нулевым»
void NavTree::updateBase()
{
    if (m_pendingBase)
        return;
    m_pendingBase = true;
    QTimer::singleShot(0, this, [this] {
        m_pendingBase = false;
        QModelIndex idx = indexAt(QPoint(4, 1));
        int minDepth = -1;
        const int bottom = viewport()->height();
        for (int guard = 0; idx.isValid() && guard < 2000; ++guard) {
            const QRect r = visualRect(idx);
            if (r.top() > bottom)
                break;
            const int d = depthOf(idx);
            if (minDepth < 0 || d < minDepth)
                minDepth = d;
            if (minDepth == 0)
                break;
            idx = indexBelow(idx);
        }
        const int base = qMax(0, minDepth);
        if (base != m_base) {
            m_base = base;
            viewport()->update();
        }
    });
}
