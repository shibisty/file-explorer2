#pragma once

#include "connections.h"
#include "searchengine.h"
#include "vfs.h"

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QThread>
#include <QWaitCondition>

#include <atomic>
#include <deque>
#include <functional>
#include <memory>

class QWidget;

// Поток сессии: очередь задач, все обращения к провайдеру — только отсюда.
class SessionThread : public QThread
{
public:
    explicit SessionThread(Provider *provider);
    ~SessionThread() override;
    void post(std::function<void(Provider *, bool opened, const QString &openError)> job);
    void stop();
    bool shutdown(int waitMs); // остановить и подождать; false — поток ещё занят

protected:
    void run() override;

private:
    Provider *m_provider;
    QMutex m_mutex;
    QWaitCondition m_cond;
    std::deque<std::function<void(Provider *, bool, const QString &)>> m_jobs;
    bool m_stop = false;
};

// Подключение к одному архиву или серверу; общее для всех вкладок.
class VfsSession : public QObject
{
    Q_OBJECT
public:
    using ListCallback = std::function<void(bool ok, const QVector<VEntry> &entries, const QString &error)>;
    using DoneCallback = std::function<void(bool ok, const QString &error)>;
    using Job = std::function<bool(Provider *, QString *err)>;
    using Cancel = std::shared_ptr<std::atomic<bool>>;

    VfsSession(const QString &root, Provider *provider, bool writable, QObject *parent = nullptr);
    ~VfsSession() override;

    QString root() const { return m_root; }
    bool shutdown(int waitMs) { return m_thread->shutdown(waitMs); }
    bool writable() const { return m_writable; }

    void list(const QString &path, QObject *ctx, const ListCallback &cb, bool useCache = true);
    bool cached(const QString &path, QVector<VEntry> *out) const;
    void invalidate(const QString &path);
    void exec(QObject *ctx, const Job &job, const DoneCallback &done);

    // Поиск по всему дереву ниже path: найденное приходит пачками.
    void search(const QString &path, const SearchQuery &query, const Cancel &cancel, QObject *ctx,
                const std::function<void(const QVector<SearchHit> &)> &hits,
                const std::function<void(qint64 scanned, qint64 dirs)> &progress, const DoneCallback &done);

signals:
    void changed(const QString &dir); // содержимое папки изменилось

private:
    QString m_root;
    bool m_writable;
    SessionThread *m_thread;
    QHash<QString, QVector<VEntry>> m_cache;
};

class VfsManager : public QObject
{
    Q_OBJECT
public:
    static VfsManager *instance();
    void setUiParent(QWidget *w) { m_ui = w; }
    QWidget *uiParent() const { return m_ui; }

    // Возвращает сессию для адреса (создаёт при первом обращении; может спросить пароль или открыть браузер для входа).
    VfsSession *session(const VLocation &loc, QString *error);
    VfsSession *existing(const QString &root) const { return m_sessions.value(root); }
    void close(const QString &root);
    void closeAll();

    // Подписи для адресной строки и вкладок
    QString rootTitle(const VLocation &loc) const;
    QString displayPath(const QString &path) const;

    // Блокирующие вопросы пользователю из потоков сессий
    bool askYesNo(const QString &title, const QString &text);
    QString askSecret(const QString &title, const QString &label, bool *ok);
    void saveProfile(const ConnectionProfile &p); // из потока сессии — сохранить обновлённые токены

    static QString tempDirFor(const QString &root);

signals:
    void sessionClosed(const QString &root);

private:
    VfsManager() = default;
    QPointer<QWidget> m_ui;
    QHash<QString, VfsSession *> m_sessions;
};

Provider *createProvider(const ConnectionProfile &profile, QString *error);
