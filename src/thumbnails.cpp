#include "thumbnails.h"

#include "i18n.h"
#include "uiutil.h"
#include "searchmodel.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
#include <QListView>
#include <QTextLayout>
#include <QRunnable>

ThumbnailCache::ThumbnailCache(QObject *parent)
    : QObject(parent)
    , m_cache(600)
{
    m_pool.setMaxThreadCount(qBound(2, QThread::idealThreadCount() / 2, 6));
}

ThumbnailCache::~ThumbnailCache()
{
    m_pool.clear();
    m_pool.waitForDone();
}

bool ThumbnailCache::isImageFile(const QString &path)
{
    static const QSet<QString> exts = [] {
        QSet<QString> s;
        for (const QByteArray &f : QImageReader::supportedImageFormats())
            s.insert(QString::fromLatin1(f).toLower());
        s.remove(QStringLiteral("svg")); // svg и так видно по значку, а рендер дорогой
        s.remove(QStringLiteral("pdf"));
        return s;
    }();
    const int dot = path.lastIndexOf(u'.');
    if (dot < 0)
        return false;
    return exts.contains(path.mid(dot + 1).toLower());
}

QPixmap ThumbnailCache::get(const QString &path, int size)
{
    const QString key = path + u'|' + QString::number(size);
    if (QPixmap *p = m_cache.object(key))
        return *p;
    if (m_pending.contains(key))
        return {};
    m_pending.insert(key);

    m_pool.start(QRunnable::create([this, path, size, key] {
        QImage img;
        const QFileInfo fi(path);
        if (fi.size() < 200ll * 1024 * 1024) {
            QImageReader r(path);
            r.setAutoTransform(true);
            const QSize s = r.size();
            if (s.isValid() && (s.width() > size || s.height() > size))
                r.setScaledSize(s.scaled(size, size, Qt::KeepAspectRatio));
            img = r.read();
            if (!img.isNull() && (img.width() > size || img.height() > size))
                img = img.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
        QMetaObject::invokeMethod(this, [this, key, img] {
            m_pending.remove(key);
            // Пустая картинка тоже кэшируется, чтобы не читать битый файл снова.
            m_cache.insert(key, new QPixmap(img.isNull() ? QPixmap() : QPixmap::fromImage(img)));
            emit ready();
        }, Qt::QueuedConnection);
    }));
    return {};
}

void ThumbnailCache::cancelPending()
{
    m_pool.clear();
    m_pending.clear();
}

void ThumbnailDelegate::initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const
{
    QStyledItemDelegate::initStyleOption(option, index);
    if (option->decorationSize.width() < 48)
        return;
    const QString path = index.data(QFileSystemModel::FilePathRole).toString();
    if (path.isEmpty() || !ThumbnailCache::isImageFile(path))
        return;
    qreal dpr = 1.0;
    if (auto *view = qobject_cast<const QAbstractItemView *>(option->widget))
        dpr = view->devicePixelRatioF();
    const int px = int(option->decorationSize.width() * dpr);
    QPixmap pm = m_cache->get(path, px);
    if (pm.isNull())
        return;
    pm.setDevicePixelRatio(dpr);
    option->icon = QIcon(pm);
}


namespace {

const QListView *iconModeView(const QStyleOptionViewItem &option)
{
    const auto *lv = qobject_cast<const QListView *>(option.widget);
    return lv && lv->viewMode() == QListView::IconMode && lv->gridSize().isValid() ? lv : nullptr;
}

// До двух строк текста в ширину width: перенос по словам, при необходимости — по буквам
QStringList twoLines(const QString &text, const QFont &font, int width)
{
    QTextLayout layout(text, font);
    QTextOption opt(Qt::AlignHCenter);
    opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(opt);
    layout.beginLayout();
    QStringList out;
    while (out.size() < 2) {
        QTextLine line = layout.createLine();
        if (!line.isValid())
            break;
        line.setLineWidth(width);
        if (out.size() == 1) {
            // вторая строка — до конца текста, лишнее уходит в многоточие
            const QString rest = text.mid(line.textStart());
            out << QFontMetrics(font).elidedText(rest, Qt::ElideRight, width);
            break;
        }
        out << text.mid(line.textStart(), line.textLength()).trimmed();
    }
    layout.endLayout();
    return out;
}

} // namespace

QSize ThumbnailDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    if (const QListView *lv = iconModeView(option))
        return lv->gridSize() - QSize(lv->spacing() * 2, lv->spacing() * 2);
    return QStyledItemDelegate::sizeHint(option, index);
}

void ThumbnailDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    if (!iconModeView(option)) {
        QStyledItemDelegate::paint(p, option, index);
        return;
    }
    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QWidget *w = opt.widget;
    QStyle *st = w ? w->style() : QApplication::style();

    // фон (наведение, выделение) — системный, на всю клетку
    QStyleOptionViewItem bg = opt;
    bg.text.clear();
    bg.icon = QIcon();
    st->drawPrimitive(QStyle::PE_PanelItemViewItem, &bg, p, w);

    const QRect r = opt.rect.adjusted(4, 4, -4, -4);
    const QSize ds = opt.decorationSize;
    const QRect iconRect(r.left() + (r.width() - ds.width()) / 2, r.top(), ds.width(), ds.height());
    const QIcon::Mode mode = !(opt.state & QStyle::State_Enabled) ? QIcon::Disabled
                             : (opt.state & QStyle::State_Selected) ? QIcon::Selected
                                                                     : QIcon::Normal;
    opt.icon.paint(p, iconRect, Qt::AlignCenter, mode);

    const QStringList lines = twoLines(opt.text, opt.font, r.width());
    const int lh = opt.fontMetrics.height();
    int y = iconRect.bottom() + 4;
    const QString base = baseStyleName().toLower();
    const bool solid = false; // подложка выделения полупрозрачная (UiScale) — текст обычный
    Q_UNUSED(base)
    p->save();
    p->setFont(opt.font);
    p->setPen(opt.palette.color(QPalette::Normal, solid ? QPalette::HighlightedText : QPalette::Text));
    for (const QString &line : lines) {
        p->drawText(QRect(r.left(), y, r.width(), lh), Qt::AlignHCenter | Qt::AlignVCenter, line);
        y += lh;
    }
    p->restore();
}
