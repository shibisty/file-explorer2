#pragma once

#include <QAbstractTableModel>
#include <QFileSystemModel>
#include <QHash>
#include <QIcon>
#include <QPointer>
#include <QVector>

class QFileIconProvider;
class QFileSystemWatcher;
class QTimer;

// Содержимое локальной папки для списка файлов (вместо QFileSystemModel).
//  • Чтение — в фоне, целиком (имя, размер, дата — это дёшево), сортировка — там же.
//  • Строки отдаются виду порциями (canFetchMore/fetchMore): прокрутили вниз — подгрузилось
//    ещё; значки, типы и миниатюры считаются только для показанных строк.
//  • Кэш списков: папка, которую уже открывали, показывается сразу (из памяти или с диска),
//    а свежий список читается в фоне и применяется точечно — без сброса прокрутки и выделения.
//  • Вкладка в фоне не читает папку, пока её не покажут (activate()).
//  • Пустой путь — «Этот компьютер»: список дисков.
// Колонки как у QFileSystemModel: Имя, Размер, Тип, Дата изменения.
class FsModel : public QAbstractTableModel
{
    Q_OBJECT
public:
    explicit FsModel(QObject *parent = nullptr);
    ~FsModel() override;

    // совместимость с QFileSystemModel
    enum Roles { FilePathRole = QFileSystemModel::FilePathRole, FileNameRole = QFileSystemModel::FileNameRole };
    void setIconProvider(QFileIconProvider *p) { m_icons = p; }

    // Открыть папку. active=false — только показать кэш, читать при activate().
    void setRootPath(const QString &path, bool active = true);
    QString rootPath() const { return m_path; }
    void activate();          // вкладку показали: прочитать, если ещё не читали
    void refresh();           // F5: перечитать сейчас
    bool isLoading() const { return m_loading; }
    int totalCount() const { return int(m_entries.size()); }
    void fetchAll();          // показать все строки (Выделить всё)

    QModelIndex index(const QString &path);            // догружает порции до нужной строки
    QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
    QString filePath(const QModelIndex &index) const;
    bool isDir(const QModelIndex &index) const;
    qint64 size(const QModelIndex &index) const;
    QModelIndex mkdir(const QString &name);             // создать папку и вернуть её строку

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role = Qt::EditRole) override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool canFetchMore(const QModelIndex &parent) const override;
    void fetchMore(const QModelIndex &parent) override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;
    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;
    Qt::DropActions supportedDragActions() const override;
    Qt::DropActions supportedDropActions() const override;

    struct Entry
    {
        QString name;
        qint64 size = 0;
        qint64 mtime = 0; // мс
        quint8 flags = 0; // Dir, Link, Hidden, Special, GitRepo
    };
    enum EntryFlag : quint8 { Dir = 1, Link = 2, Hidden = 4, Special = 8, GitRepo = 16 };

signals:
    void directoryLoaded(const QString &path);

private:
    void startScan(bool delayed);
    void onScanned(quint64 generation, const QString &path, qint64 dirMtime, QVector<Entry> entries, bool ok);
    void applyDiff(QVector<Entry> fresh);
    void sortEntries(QVector<Entry> &v) const;
    bool lessThan(const Entry &a, const Entry &b) const;
    QString pathOf(const Entry &e) const;
    QIcon iconFor(const Entry &e) const;
    QString typeFor(const Entry &e) const;
    void onGitChanged(const QString &repo);
    void loadDrives();

    QString m_path;
    QVector<Entry> m_entries;   // вся папка, отсортирована
    int m_shown = 0;            // сколько строк уже отдано виду
    quint64 m_generation = 0;
    bool m_active = true;
    bool m_scanned = false;     // текущий путь прочитан с диска
    bool m_loading = false;
    bool m_drives = false;
    int m_sortColumn = 0;
    Qt::SortOrder m_sortOrder = Qt::AscendingOrder;
    QFileIconProvider *m_icons = nullptr;
    QFileSystemWatcher *m_watcher;
    QTimer *m_rescan;
    QTimer *m_gitTimer = nullptr;
    mutable QHash<QString, QIcon> m_iconCache;
    mutable QHash<QString, QString> m_typeCache;
};
