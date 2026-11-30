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

    // Режим значков: подпись в две строки (перенос по словам, длинное слово — по буквам,
    // что не влезло — многоточие в конце второй строки), как в Проводнике
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;

protected:
    void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override;

private:
    ThumbnailCache *m_cache;
};

#include "fsmodel.h" // FsModel — своя модель папки (раньше была здесь)
