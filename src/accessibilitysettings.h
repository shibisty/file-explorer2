#pragma once

#include <QWidget>

class QButtonGroup;
class QSpinBox;
class QTimer;

// Раздел «Специальные возможности»: готовые размеры интерфейса и тонкая настройка
class AccessibilitySettings : public QWidget
{
    Q_OBJECT
public:
    explicit AccessibilitySettings(QWidget *parent = nullptr);

private:
    void fill();
    void applyCustom();

    QButtonGroup *m_presets;
    QSpinBox *m_font, *m_toolbar, *m_list, *m_tab, *m_row, *m_control, *m_tile;
    QTimer *m_apply;
    bool m_filling = false;
};
