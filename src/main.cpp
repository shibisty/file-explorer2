#include "archive.h"
#include "i18n.h"
#include "mainwindow.h"
#include "pty.h"
#include "searchengine.h"
#include "uiutil.h"

#include <QApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QTranslator>
#include <QSettings>

#include <cstring>

int main(int argc, char *argv[])
{
    // Повышенный посредник терминала администратора: без окон, сразу к делу
    if (argc > 1 && std::strcmp(argv[1], "--pty-helper") == 0)
        return runPtyHelper(argc, argv);

    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("Explorer2"));
    QApplication::setApplicationName(QStringLiteral("Explorer2"));

    QSettings settings;
    I18n::setLanguage(settings.contains(QStringLiteral("language"))
                          ? I18n::fromCode(settings.value(QStringLiteral("language")).toString())
                          : I18n::systemDefault());
    applyTheme(currentThemeSetting());

    // Стандартные кнопки и диалоги Qt (Да/Нет, Отмена…) на выбранном языке
    static QTranslator qtTr;
    const QString code = I18n::code(I18n::language());
    for (const QString &dir : {QCoreApplication::applicationDirPath() + QStringLiteral("/translations"),
                               QLibraryInfo::path(QLibraryInfo::TranslationsPath)}) {
        if (qtTr.load(QStringLiteral("qtbase_") + code, dir)) {
            QCoreApplication::installTranslator(&qtTr);
            break;
        }
    }

    // Поиск заглядывает внутрь архивов (через 7-Zip или tar)
    setArchiveLister([](const QString &archive, const auto &emitEntry) {
        QVector<ArchiveTool::Item> items;
        QString err;
        if (!ArchiveTool::list(archive, QString(), items, &err))
            return false;
        for (const ArchiveTool::Item &it : std::as_const(items)) {
            const int slash = it.path.lastIndexOf(u'/');
            emitEntry(slash <= 0 ? QStringLiteral("/") : it.path.left(slash), it.path.mid(slash + 1), it.isDir, it.size, it.mtime);
        }
        return true;
    });

    QString start;
    const QStringList args = app.arguments();
    if (args.size() > 1)
        start = QDir::fromNativeSeparators(args.at(1));

    MainWindow w(start);
    w.show();
    return app.exec();
}
