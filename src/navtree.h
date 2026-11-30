#pragma once

#include <QTreeView>

// Дерево папок в левой панели, без горизонтальной прокрутки:
//  • отступ на уровень — вдвое меньше обычного;
//  • дерево «едет» влево вслед за прокруткой: самый мелкий из видимых уровней
//    рисуется у левого края, а при прокрутке вверх отступы возвращаются;
//  • если уровней больше, чем помещается по ширине, отступ дальше не растёт —
//    глубину показывает цветная подложка строки и полоски слева.
// Строки и стрелки рисует свой делегат; QTreeView отвечает только за модель,
// раскрытие, прокрутку и выделение.
class NavTree : public QTreeView
{
    Q_OBJECT
public:
    explicit NavTree(QWidget *parent = nullptr);

    int indentStep() const;                 // отступ на уровень
    int baseDepth() const { return m_base; } // столько уровней «съедено» сдвигом
    int maxLevels() const;                  // сколько уровней отступа помещается
    int depthOf(const QModelIndex &index) const;
    QRect arrowRect(const QModelIndex &index, const QRect &row) const;
    int contentX(const QModelIndex &index) const; // левый край стрелки (от края строки)

protected:
    void mousePressEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;
    void scrollContentsBy(int dx, int dy) override;
    void rowsInserted(const QModelIndex &parent, int start, int end) override;

private:
    void updateBase();
    int m_base = 0;
    bool m_pendingBase = false;
};
