// Консольная проверка движка поиска:  explorer2_bench <папка> <запрос...>
#include "searchengine.h"

#include <QCoreApplication>
#include <QTextStream>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    QTextStream out(stdout);
    if (args.size() < 3) {
        out << "usage: explorer2_bench <dir> <query>\n";
        return 1;
    }
    SearchOptions opt;
    opt.includeHidden = qEnvironmentVariableIsSet("HIDDEN");
    QString err;
    const SearchQuery q = SearchQuery::parse(args.mid(2).join(u' '), opt, &err);
    if (!err.isEmpty())
        out << "error: " << err << "\n";
    SearchEngine eng;
    qint64 hits = 0;
    QStringList sample;
    QObject::connect(&eng, &SearchEngine::finished, &app, [&](bool, qint64 ms) {
        for (const SearchHit &h : eng.takeHits()) {
            ++hits;
            if (sample.size() < 10)
                sample << h.fullPath();
        }
        for (const QString &s : sample)
            out << "  " << s << "\n";
        out << "hits=" << hits << " scanned=" << eng.scannedEntries() << " dirs=" << eng.scannedDirs()
            << " time=" << ms << "ms\n";
        out.flush();
        app.quit();
    });
    eng.start({args.at(1)}, q, opt);
    return app.exec();
}
