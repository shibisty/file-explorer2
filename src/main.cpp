#include "mainwindow.h"

#include <QApplication>
#include <QDir>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("Explorer2"));
    QApplication::setApplicationName(QStringLiteral("Explorer2"));

    QString start;
    const QStringList args = app.arguments();
    if (args.size() > 1)
        start = QDir::fromNativeSeparators(args.at(1));

    MainWindow w(start);
    w.show();
    return app.exec();
}
