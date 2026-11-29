#pragma once

#include <QIcon>
#include <QStringList>
#include <QWidget>

class QHBoxLayout;
class QLineEdit;
class QStackedWidget;
class QToolButton;

// Адресная строка в стиле Проводника: «Этот компьютер › C: › Users › …».
// Щелчок по пустому месту превращает её в поле ввода пути.
class AddressBar : public QWidget
{
    Q_OBJECT
public:
    explicit AddressBar(QWidget *parent = nullptr);

    void setPath(const QString &path, const QString &suffixLabel = QString());
    QString path() const { return m_path; }
    void startEditing();

    static QString displayName(const QString &path);

signals:
    void pathRequested(const QString &path);

protected:
    void resizeEvent(QResizeEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    struct Crumb
    {
        QString path;
        QString label;
        QIcon icon;
    };
    void rebuild();
    void relayout();
    void showSubdirMenu(QToolButton *button, const QString &path);
    void finishEditing(bool accept);

    QString m_path;
    QString m_suffix;
    QList<Crumb> m_crumbs;
    QStackedWidget *m_stack;
    QWidget *m_crumbArea;
    QHBoxLayout *m_crumbLayout;
    QToolButton *m_overflow;
    QList<QWidget *> m_crumbWidgets; // пары [кнопка, разделитель] для каждого сегмента
    QLineEdit *m_edit;
};
