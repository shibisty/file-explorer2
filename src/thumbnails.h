#pragma once

#include <QCache>
#include <QFileSystemModel>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QStyledItemDelegate>
#include <QThreadPool>

// Миниатюры изображений для режимов «Значки»: читаются в фоне, с уменьшением при декодировании.
class ThumbnailCache : public QObject
{
    Q_OBJECT
public:
    explicit ThumbnailCache(QObject *parent = nullptr);
    ~ThumbnailCache() override;

    QPixmap get(const QString &path, int size); // пусто, если ещё не готово (тогда ставится в очередь)
    void cancelPending();
    static bool isImageFile(const QString &path);

signals:
    void ready();

private:
    QCache<QString, QPixmap> m_cache;
    QSet<QString> m_pending;
    QThreadPool m_pool;
};

class ThumbnailDelegate : public QStyledItemDelegate
{
public:
    ThumbnailDelegate(ThumbnailCache *cache, QObject *parent)
        : QStyledItemDelegate(parent), m_cache(cache) {}

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override;

private:
    ThumbnailCache *m_cache;
};

// Модель файловой системы с подписями и размерами как в Проводнике.
class FsModel : public QFileSystemModel
{
public:
    using QFileSystemModel::QFileSystemModel;
    QVariant data(const QModelIndex &index, int role) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role) const override;
};
