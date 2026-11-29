#include "i18n.h"

#include <QHash>
#include <QLocale>

namespace {
Lang g_lang = Lang::Ru;

const QHash<QByteArray, const char *> &english()
{
    static const QHash<QByteArray, const char *> map = [] {
        QHash<QByteArray, const char *> m;
        static const char *const pairs[][2] = {
#include "i18n_en.inc"
        };
        for (const auto &p : pairs)
            m.insert(QByteArray(p[0]), p[1]);
        return m;
    }();
    return map;
}
} // namespace

namespace I18n {
void setLanguage(Lang lang) { g_lang = lang; }
Lang language() { return g_lang; }
Lang fromCode(const QString &code) { return code == QLatin1String("en") ? Lang::En : Lang::Ru; }
QString code(Lang lang) { return lang == Lang::En ? QStringLiteral("en") : QStringLiteral("ru"); }
Lang systemDefault()
{
    // При первом запуске — русский, если система не англоязычная
    return QLocale::system().language() == QLocale::English ? Lang::En : Lang::Ru;
}
} // namespace I18n

QString L(const char *ru)
{
    if (g_lang == Lang::En) {
        const auto &m = english();
        const auto it = m.constFind(QByteArray::fromRawData(ru, int(qstrlen(ru))));
        if (it != m.constEnd())
            return QString::fromUtf8(*it);
    }
    return QString::fromUtf8(ru);
}
