#pragma once

#include <QIcon>
#include <QList>
#include <QPoint>
#include <QStringList>

#include <memory>

class QWidget;

// Классическое контекстное меню оболочки Windows (IContextMenu) — со всеми пунктами,
// которые добавляют программы (7-Zip, Git, антивирус…). Пункты читаются в нашу структуру,
// а выполняются обратно через оболочку. На других системах — пусто.
class ShellMenu
{
public:
    struct Item
    {
        QString text;      // с '&' для мнемоники
        QIcon icon;
        QString verb;      // канонический глагол в нижнем регистре: open, cut, copy, delete, rename, properties, 7-zip…
        int id = 0;        // команда для invoke()
        bool separator = false;
        bool isDefault = false;
        bool enabled = true;
        bool checked = false;
        QList<Item> children;
    };

    explicit ShellMenu(QWidget *owner);
    ~ShellMenu();

    bool loadForItems(const QStringList &paths, bool extended);
    bool loadForBackground(const QString &folder, bool extended);
    QList<Item> items() const;
    void invoke(int id, const QPoint &globalPos, const QString &directory);

private:
    struct Impl;
    std::unique_ptr<Impl> d;
};
