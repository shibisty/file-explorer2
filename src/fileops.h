#pragma once

#include <QStringList>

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

} // namespace FileOps
