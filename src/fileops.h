#pragma once

#include <QStringList>
#include <QVector>

#include <functional>

class QWidget;

// Операции с файлами. На Windows — через оболочку (SHFileOperation / ShellExecuteEx):
// родные окна прогресса, корзина, отмена через Ctrl+Z в Проводнике, запрос при совпадении имён.
namespace FileOps {

bool copyOrMove(QWidget *parent, const QStringList &sources, const QString &destDir, bool move);
bool remove(QWidget *parent, const QStringList &paths, bool permanent);
void showProperties(QWidget *parent, const QString &path);
void revealInSystemExplorer(const QString &path);
void openPath(const QString &path);
void openWith(QWidget *parent, const QString &path);

// Буфер обмена совместим с Проводником: «Вырезать» здесь → «Вставить» там и наоборот.
void setClipboard(const QStringList &paths, bool cut);
QStringList clipboardPaths(bool *cut);

QString uniqueName(const QString &dir, const QString &base);

// ---- Конфликты имён при копировании/перемещении/загрузке
struct ConflictSource
{
    QString name;
    bool isDir = false;
    qint64 size = -1;  // -1 — неизвестно
    qint64 mtime = 0;  // мс от эпохи
};
struct ConflictTarget
{
    bool exists = false;
    bool isDir = false;
    qint64 size = -1;
    qint64 mtime = 0;
};
struct PlanItem
{
    bool skip = false;
    bool replace = false; // заменить существующий (для папок — слить)
    QString destName;
};
using TargetLookup = std::function<ConflictTarget(const QString &name)>;

// Для каждого источника решает, что делать при совпадении имени: спрашивает
// «Заменить / Пропустить / Сохранить оба» (с флажком «для всех»).
// sameFolder — копия в ту же папку: имя «… - копия» без вопросов.
// Возвращает false, если пользователь отменил операцию.
bool resolveConflicts(QWidget *parent, const QVector<ConflictSource> &sources, const TargetLookup &lookup,
                      bool sameFolder, QVector<PlanItem> *plan);
TargetLookup localLookup(const QString &dir);

} // namespace FileOps
