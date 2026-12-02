#pragma once

#include "dircache.h"

#include <QAbstractItemModel>
#include <QHash>
#include <QIcon>

#include <functional>

class QFileSystemWatcher;

// Модель дерева папок для левой панели: ленивая (ветка читается при раскрытии)
// и на кэше DirCache (раскрывавшаяся раньше и не изменившаяся папка — мгновенно).
// Раскрытые папки отслеживаются: изменения на диске обновляют только свою ветку,
// а раскрытые ветки при этом не схлопываются.
class DirTreeModel : public QAbstractItemModel
{
    Q_OBJECT
public:
    explicit DirTreeModel(QObject *parent = nullptr);
    ~DirTreeModel() override;

    QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
    QModelIndex parent(const QModelIndex &child) const override;
    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    bool hasChildren(const QModelIndex &parent = QModelIndex()) const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;

    QString filePath(const QModelIndex &index) const;
    // Раскрыть путь до папки (ветки читаются по мере надобности); done — с её индексом
    void reveal(const QString &path, std::function<void(const QModelIndex &)> done);
    // Раскрытые папки — под наблюдением; свёрнутые — нет (их проверит дата при раскрытии)
    void setWatched(const QModelIndex &index, bool on);

private:
    struct Node
    {
        QString name;
        QString path;     // с «/»; корни: «C:/», «/»
        Node *parent = nullptr;
        QList<Node *> children;
        char flags = 0;   // DirCache::Flag
        bool drive = false;
        bool fetched = false;   // список подпапок получен
        bool requested = false; // запрошен
        bool verified = false;  // список сверен с диском (не только из кэша)
    };

    Node *nodeOf(const QModelIndex &index) const;
    QModelIndex indexOf(Node *n) const;
    Node *findPath(const QString &path) const;
    mutable QHash<QString, bool> m_isRepo;   // папка — корень git-репозитория
    mutable QHash<int, QIcon> m_gitIcons;   // цветные папки по состоянию
    void apply(Node *n, const DirCache::Listing &l);
    void deleteNode(Node *n);
    void onUpdated(const QString &path, const DirCache::Listing &l);
    void onFailed(const QString &path);
    void tryReveal();
    static QString key(const QString &path);
    static QString childPath(const Node *parent, const QString &name);

    Node *m_root;
    QHash<QString, Node *> m_byPath;  // прочитанные (fetched) узлы
    QHash<QString, Node *> m_pending; // запрошенные, ждут первого чтения
    QFileSystemWatcher *m_watcher;
    mutable QHash<QString, QIcon> m_icons;
    QIcon m_folderIcon;

    struct Reveal
    {
        QString path;
        std::function<void(const QModelIndex &)> done;
    };
    QList<Reveal> m_reveals;
};
