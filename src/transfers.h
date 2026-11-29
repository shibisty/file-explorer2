#pragma once

#include <QStringList>

#include <functional>

class QWidget;

// Копирование и перемещение между любыми расположениями: диск, архивы, серверы, облака.
// Источники и назначение — адреса (локальные пути или виртуальные адреса, см. vfs.h).
// done вызывается в потоке интерфейса со списком затронутых путей (источников).
namespace Transfers {
void copyOrMove(QWidget *parent, const QStringList &sources, const QString &destFolder, bool move,
                const std::function<void(const QStringList &touched)> &done = nullptr);

// Открыть файл из архива/сервера: скачать во временную папку и запустить.
void openVirtualFile(QWidget *parent, const QString &path);

// Удаление на сервере (с подтверждением)
void removeVirtual(QWidget *parent, const QStringList &paths, const std::function<void()> &done);
} // namespace Transfers
