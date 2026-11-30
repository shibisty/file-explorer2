#pragma once

#include "uiutil.h"

#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QSplitter>
#include <QSplitterHandle>

// Ручка между панелями: хватаем и тянем мышью; под курсором подсвечивается акцентным цветом
class GripHandle : public QSplitterHandle
{
public:
    GripHandle(Qt::Orientation o, QSplitter *parent) : QSplitterHandle(o, parent)
    {
        setAttribute(Qt::WA_Hover);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const bool hot = underMouse() || m_down;
        QColor c = hot ? accentColor() : palette().color(QPalette::Mid);
        if (!hot)
            c.setAlphaF(0.55);
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        const QRectF r = rect();
        if (orientation() == Qt::Horizontal) {
            // вертикальная ручка: полоска при наведении, иначе три точки посередине
            if (hot)
                p.drawRoundedRect(QRectF(r.center().x() - 1.5, r.top() + 4, 3, r.height() - 8), 1.5, 1.5);
            else
                for (int i = -1; i <= 1; ++i)
                    p.drawEllipse(QPointF(r.center().x(), r.center().y() + i * 6), 1.3, 1.3);
        } else {
            if (hot)
                p.drawRoundedRect(QRectF(r.left() + 4, r.center().y() - 1.5, r.width() - 8, 3), 1.5, 1.5);
            else
                for (int i = -1; i <= 1; ++i)
                    p.drawEllipse(QPointF(r.center().x() + i * 6, r.center().y()), 1.3, 1.3);
        }
    }
    void mousePressEvent(QMouseEvent *e) override
    {
        m_down = true;
        update();
        QSplitterHandle::mousePressEvent(e);
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        m_down = false;
        update();
        QSplitterHandle::mouseReleaseEvent(e);
    }
    bool event(QEvent *e) override
    {
        if (e->type() == QEvent::HoverEnter || e->type() == QEvent::HoverLeave)
            update();
        return QSplitterHandle::event(e);
    }

private:
    bool m_down = false;
};

class GripSplitter : public QSplitter
{
public:
    GripSplitter(Qt::Orientation o, QWidget *parent) : QSplitter(o, parent) {}

protected:
    QSplitterHandle *createHandle() override { return new GripHandle(orientation(), this); }
};
