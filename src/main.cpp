#include "archive.h"
#include "crashlog.h"
#include "fileusage.h"
#include "i18n.h"
#include "mainwindow.h"
#include "uiscale.h"
#include "mcpserver.h"
#include "pty.h"
#include "searchengine.h"
#include "uiutil.h"

#include <QApplication>
#include <QDir>
#include <QLibraryInfo>
#include <QTranslator>
#include "appsettings.h"

#include <cstring>

int main(int argc, char *argv[])
{
    // Повышенный посредник терминала администратора: без окон, сразу к делу
    if (argc > 1 && std::strcmp(argv[1], "--pty-helper") == 0)
        return runPtyHelper(argc, argv);
    // MCP по stdio (Claude Desktop и другие клиенты, которые запускают сервер сами):
    // мост к запущенной программе
    if (argc > 1 && std::strcmp(argv[1], "--mcp") == 0)
        return McpServer::runStdioBridge(argc, argv);
    // «Кто использует файл?» с правами администратора: без окон, результат — в JSON
    if (argc > 1 && std::strcmp(argv[1], "--who-uses") == 0)
        return FileUsage::runHelper(argc, argv);

    // Встроенный браузер (WebView2) — «родное» дочернее окно. Без этого флага Qt делает
    // родными и все соседние виджеты, а за ними панели и области: в Windows тогда
    // перестают работать перенос вкладок и перетаскивание (захват мыши у дочернего окна).
    QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    QApplication app(argc, argv);
    QApplication::setOrganizationName(QStringLiteral("Explorer2"));
    QApplication::setApplicationName(QStringLiteral("Explorer2"));
#ifdef EXPLORER2_VERSION
    QApplication::setApplicationVersion(QStringLiteral(EXPLORER2_VERSION));
#endif

    CrashLog::install(); // explorer2.log: сообщения Qt, ASSERT и цепочка вызовов при падении
    AppSettings::migrateLegacy(); // прежние версии хранили настройки в реестре
    AppSettings settings;
    I18n::setLanguage(settings.contains(QStringLiteral("language"))
                          ? I18n::fromCode(settings.value(QStringLiteral("language")).toString())
                          : I18n::systemDefault());
    setupIconTheme(); // Linux: значки из темы рабочего стола
    applyTheme(currentThemeSetting());
    UiScale::apply(); // размеры шрифта, значков, вкладок и строк («Специальные возможности»)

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

    // MCP-сервер для внешних ИИ-клиентов (только 127.0.0.1, по ключу)
    if (McpServer::enabled())
        McpServer::instance()->start();

    QString start;
    bool minimized = false;
    const QStringList args = app.arguments();
    for (int i = 1; i < args.size(); ++i) {
        if (args.at(i) == QLatin1String("--minimized"))
            minimized = true; // запуск мостом --mcp
        else if (start.isEmpty())
            start = QDir::fromNativeSeparators(args.at(i));
    }

    MainWindow w(start);
    if (minimized)
        w.showMinimized();
    else
        w.show();
    const int rc = app.exec();
    CrashLog::markCleanExit();
    return rc;
}
