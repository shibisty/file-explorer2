#include "thumbnails.h"

#include "searchmodel.h"

#include <QAbstractItemView>
#include <QFileInfo>
#include <QImageReader>
#include <QPainter>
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

QVariant FsModel::data(const QModelIndex &index, int role) const
{
    if (index.isValid() && index.column() == 1) {
        if (role == Qt::DisplayRole) {
            if (isDir(index))
                return QString();
            return formatSizeKB(size(index));
        }
    }
    return QFileSystemModel::data(index, role);
}

QVariant FsModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (orientation == Qt::Horizontal && role == Qt::DisplayRole) {
        switch (section) {
        case 0: return QStringLiteral("Имя");
        case 1: return QStringLiteral("Размер");
        case 2: return QStringLiteral("Тип");
        case 3: return QStringLiteral("Дата изменения");
        }
    }
    return QFileSystemModel::headerData(section, orientation, role);
}
