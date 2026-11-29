#pragma once

#include <QColor>
#include <QIcon>
#include <QPointer>
#include <QWidget>

class FolderView;
class Pane;
class QSplitter;
class QTimer;

// Рабочая область: до четырёх панелей со своими вкладками и размерами.
// У окна несколько областей; переключение — плитками на приборной панели снизу.
class Workspace : public QWidget
{
    Q_OBJECT
public:
    // Где лежит плитка области на приборной панели
    // снизу слева (основная), снизу справа, справа сверху, справа снизу
    enum Zone { MainZone = 0, CornerZone = 1, SideZone = 2, SideBottomZone = 3 };
    static constexpr int kZones = 4;

    explicit Workspace(const QString &id = QString(), QWidget *parent = nullptr);

    QString id;
    QString name;
    QColor color;
    Zone zone = MainZone;
    QSplitter *rows = nullptr;
    QSplitter *row[2] = {nullptr, nullptr};
    QList<Pane *> panes;
    bool twoStacked = false;
    QPointer<FolderView> active; // активная вкладка, когда область не на экране

    void relayout();             // расставить панели по строкам, поровну
    QByteArray saveSplitters() const;
    void restoreSplitters(const QByteArray &state);

    // Для плитки: что открыто в каждой панели
    struct PaneInfo
    {
        QIcon icon;   // значок текущей вкладки
        int tabs = 0;
    };
    QList<PaneInfo> summary() const;
    QList<QIcon> tabIcons(int max) const; // значки вкладок по порядку, начиная с текущей
    QString tooltip() const;
    int tabCount() const;

    static QColor paletteColor(int i);
    static QList<QColor> palette();

    void notifyChanged(); // отложенно (плитка перерисуется один раз)

signals:
    void changed();

private:
    QTimer *m_changeTimer = nullptr;
};

// Рабочая область, в которой лежит виджет (или nullptr)
Workspace *workspaceOf(const QWidget *w);
