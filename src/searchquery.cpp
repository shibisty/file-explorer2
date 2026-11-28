#include "searchquery.h"

#include <QDate>
#include <QDateTime>
#include <QHash>
#include <QStringList>

namespace {

inline bool chEq(QChar a, QChar b, Qt::CaseSensitivity cs)
{
    if (a == b)
        return true;
    return cs == Qt::CaseInsensitive && a.toCaseFolded() == b.toCaseFolded();
}

QStringList tokenize(const QString &text)
{
    QStringList out;
    QString cur;
    bool inQuotes = false;
    for (QChar c : text) {
        if (c == u'"') {
            inQuotes = !inQuotes;
            continue;
        }
        if (!inQuotes && c.isSpace()) {
            if (!cur.isEmpty())
                out << cur;
            cur.clear();
            continue;
        }
        cur += c;
    }
    if (!cur.isEmpty())
        out << cur;
    return out;
}

const QHash<QString, QStringList> &typeMap()
{
    static const QHash<QString, QStringList> map = [] {
        QHash<QString, QStringList> m;
        const QStringList image = {"jpg", "jpeg", "jpe", "jfif", "png", "gif", "bmp", "webp", "tif", "tiff",
                                   "ico", "svg", "heic", "heif", "avif", "psd", "raw", "cr2", "cr3", "nef",
                                   "arw", "dng", "orf", "rw2", "tga", "exr", "hdr", "dds"};
        const QStringList video = {"mp4", "mkv", "avi", "mov", "wmv", "flv", "webm", "m4v", "mpg", "mpeg",
                                   "3gp", "ts", "m2ts", "mts", "vob", "ogv"};
        const QStringList audio = {"mp3", "wav", "flac", "aac", "ogg", "oga", "m4a", "wma", "opus", "aiff",
                                   "aif", "mid", "midi", "ape", "alac"};
        const QStringList doc = {"pdf", "doc", "docx", "xls", "xlsx", "xlsm", "ppt", "pptx", "odt", "ods",
                                 "odp", "rtf", "txt", "md", "csv", "epub", "djvu", "fb2", "mobi", "xps"};
        const QStringList archive = {"zip", "rar", "7z", "tar", "gz", "bz2", "xz", "tgz", "iso", "cab",
                                     "zst", "lz", "lzma", "img", "vhd", "vhdx"};
        const QStringList code = {"c", "cc", "cpp", "cxx", "h", "hh", "hpp", "hxx", "cs", "java", "kt",
                                  "js", "mjs", "ts", "jsx", "tsx", "py", "rb", "go", "rs", "php", "html",
                                  "htm", "css", "scss", "less", "json", "xml", "yml", "yaml", "toml", "ini",
                                  "sql", "sh", "bat", "cmd", "ps1", "lua", "swift", "qml", "cmake", "pro",
                                  "vue", "dart", "glsl", "hlsl", "shader"};
        const QStringList exe = {"exe", "msi", "bat", "cmd", "com", "lnk", "ps1", "appx", "msix", "scr"};
        const QStringList font = {"ttf", "otf", "woff", "woff2", "fon", "ttc"};
        for (const char *k : {"image", "images", "picture", "pic", "photo", "изображение", "картинка", "фото"})
            m.insert(QString::fromUtf8(k), image);
        for (const char *k : {"video", "movie", "видео", "фильм"})
            m.insert(QString::fromUtf8(k), video);
        for (const char *k : {"audio", "music", "sound", "аудио", "музыка"})
            m.insert(QString::fromUtf8(k), audio);
        for (const char *k : {"doc", "docs", "document", "документ", "документы"})
            m.insert(QString::fromUtf8(k), doc);
        for (const char *k : {"archive", "zip", "архив"})
            m.insert(QString::fromUtf8(k), archive);
        for (const char *k : {"code", "source", "src", "код"})
            m.insert(QString::fromUtf8(k), code);
        for (const char *k : {"exe", "app", "program", "программа", "приложение"})
            m.insert(QString::fromUtf8(k), exe);
        for (const char *k : {"font", "шрифт"})
            m.insert(QString::fromUtf8(k), font);
        return m;
    }();
    return map;
}

bool parseSize(QString s, qint64 *out)
{
    s = s.trimmed().toLower();
    if (s.isEmpty())
        return false;
    int i = 0;
    while (i < s.size() && (s[i].isDigit() || s[i] == u'.' || s[i] == u','))
        ++i;
    QString num = s.left(i);
    num.replace(u',', u'.');
    const QString unit = s.mid(i).trimmed();
    bool ok = false;
    const double v = num.toDouble(&ok);
    if (!ok)
        return false;
    double mul = 1;
    if (unit.isEmpty() || unit == u"b" || unit == u"б")
        mul = 1;
    else if (unit == u"k" || unit == u"kb" || unit == u"кб" || unit == u"к")
        mul = 1024.0;
    else if (unit == u"m" || unit == u"mb" || unit == u"мб" || unit == u"м")
        mul = 1024.0 * 1024;
    else if (unit == u"g" || unit == u"gb" || unit == u"гб" || unit == u"г")
        mul = 1024.0 * 1024 * 1024;
    else if (unit == u"t" || unit == u"tb" || unit == u"тб")
        mul = 1024.0 * 1024 * 1024 * 1024;
    else
        return false;
    *out = qint64(v * mul);
    return true;
}

bool parseDate(const QString &s, qint64 *start, qint64 *end)
{
    // Возвращает границы суток [start, end).
    QDate d = QDate::fromString(s, Qt::ISODate);
    if (!d.isValid())
        d = QDate::fromString(s, QStringLiteral("dd.MM.yyyy"));
    if (!d.isValid()) {
        bool ok = false;
        const int year = s.toInt(&ok);
        if (ok && year > 1900 && year < 3000) {
            *start = QDateTime(QDate(year, 1, 1), QTime(0, 0)).toMSecsSinceEpoch();
            *end = QDateTime(QDate(year + 1, 1, 1), QTime(0, 0)).toMSecsSinceEpoch();
            return true;
        }
        return false;
    }
    *start = QDateTime(d, QTime(0, 0)).toMSecsSinceEpoch();
    *end = QDateTime(d.addDays(1), QTime(0, 0)).toMSecsSinceEpoch();
    return true;
}

} // namespace

bool wildcardMatch(QStringView s, QStringView p, Qt::CaseSensitivity cs)
{
    qsizetype si = 0, pi = 0, star = -1, mark = 0;
    const qsizetype sn = s.size(), pn = p.size();
    while (si < sn) {
        if (pi < pn && p[pi] != u'*' && (p[pi] == u'?' || chEq(p[pi], s[si], cs))) {
            ++si;
            ++pi;
        } else if (pi < pn && p[pi] == u'*') {
            star = pi++;
            mark = si;
        } else if (star >= 0) {
            pi = star + 1;
            si = ++mark;
        } else {
            return false;
        }
    }
    while (pi < pn && p[pi] == u'*')
        ++pi;
    return pi == pn;
}

SearchQuery::Glob SearchQuery::makeGlob(const QString &pattern)
{
    Glob g;
    g.pattern = pattern;
    if (pattern == u"*" || pattern == u"*.*") {
        g.mode = Glob::All;
        return g;
    }
    const auto hasWild = [](QStringView v) { return v.contains(u'*') || v.contains(u'?'); };
    const QStringView pv(pattern);
    if (pattern.startsWith(u'*') && pattern.endsWith(u'*') && pattern.size() > 2 && !hasWild(pv.mid(1, pv.size() - 2))) {
        g.mode = Glob::Contains;
        g.lit = pattern.mid(1, pattern.size() - 2);
    } else if (pattern.startsWith(u'*') && !hasWild(pv.mid(1))) {
        g.mode = Glob::Suffix; // *.jpg — самый частый случай
        g.lit = pattern.mid(1);
    } else if (pattern.endsWith(u'*') && !hasWild(pv.left(pv.size() - 1))) {
        g.mode = Glob::Prefix;
        g.lit = pattern.left(pattern.size() - 1);
    } else if (!hasWild(pv)) {
        g.mode = Glob::Exact;
        g.lit = pattern;
    } else {
        g.mode = Glob::General;
    }
    return g;
}

bool SearchQuery::globMatch(const Glob &g, QStringView name) const
{
    switch (g.mode) {
    case Glob::All: return true;
    case Glob::Suffix: return name.endsWith(g.lit, m_cs);
    case Glob::Prefix: return name.startsWith(g.lit, m_cs);
    case Glob::Contains: return name.contains(g.lit, m_cs);
    case Glob::Exact: return name.compare(g.lit, m_cs) == 0;
    case Glob::General: return wildcardMatch(name, g.pattern, m_cs);
    }
    return false;
}

bool SearchQuery::extMatch(QStringView name) const
{
    const qsizetype dot = name.lastIndexOf(u'.');
    if (dot < 0)
        return false;
    const QStringView ext = name.mid(dot + 1);
    for (const QString &e : m_exts) {
        if (ext.compare(e, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

SearchQuery SearchQuery::parse(const QString &text, const SearchOptions &opt, QString *error)
{
    SearchQuery q;
    q.m_cs = opt.caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const auto fail = [&](const QString &msg) {
        if (error)
            *error = msg;
    };

    const QStringList tokens = tokenize(text);
    for (QString tok : tokens) {
        bool negate = false;
        if (tok.size() > 1 && tok.startsWith(u'-')) {
            negate = true;
            tok.remove(0, 1);
        }

        // Регулярное выражение: re:... или /.../
        QString rx;
        if (tok.startsWith(QStringLiteral("re:"), Qt::CaseInsensitive) || tok.startsWith(QStringLiteral("regex:"), Qt::CaseInsensitive))
            rx = tok.mid(tok.indexOf(u':') + 1);
        else if (tok.size() > 2 && tok.startsWith(u'/') && tok.endsWith(u'/'))
            rx = tok.mid(1, tok.size() - 2);
        if (!rx.isEmpty()) {
            QRegularExpression re(rx, opt.caseSensitive ? QRegularExpression::NoPatternOption
                                                        : QRegularExpression::CaseInsensitiveOption);
            if (!re.isValid()) {
                fail(QStringLiteral("Ошибка в регулярном выражении: %1").arg(re.errorString()));
                continue;
            }
            re.optimize();
            q.m_regex << re;
            continue;
        }

        const int colon = tok.indexOf(u':');
        if (colon > 1 && !negate) {
            const QString key = tok.left(colon).toLower();
            const QString val = tok.mid(colon + 1);
            if (key == u"ext" || key == u"расширение") {
                for (QString e : val.split(QRegularExpression(QStringLiteral("[,;|]")), Qt::SkipEmptyParts)) {
                    if (e.startsWith(QStringLiteral("*.")))
                        e.remove(0, 2);
                    else if (e.startsWith(u'.'))
                        e.remove(0, 1);
                    q.m_exts << e.toLower();
                }
                continue;
            }
            if (key == u"type" || key == u"kind" || key == u"тип") {
                for (const QString &t : val.toLower().split(QRegularExpression(QStringLiteral("[,;|]")), Qt::SkipEmptyParts)) {
                    if (t == u"folder" || t == u"dir" || t == u"папка")
                        q.m_kind = DirsOnly;
                    else if (t == u"file" || t == u"файл")
                        q.m_kind = FilesOnly;
                    else if (typeMap().contains(t))
                        q.m_exts << typeMap().value(t);
                    else
                        fail(QStringLiteral("Неизвестный тип: %1").arg(t));
                }
                continue;
            }
            if (key == u"size" || key == u"размер") {
                const QString v = val.toLower();
                qint64 a = 0, b = 0;
                if (v == u"empty" || v == u"пустой") {
                    q.m_minSize = 0;
                    q.m_maxSize = 0;
                } else if (v == u"tiny") {
                    q.m_minSize = 0;
                    q.m_maxSize = 16 * 1024;
                } else if (v == u"small") {
                    q.m_minSize = 16 * 1024;
                    q.m_maxSize = 1024 * 1024;
                } else if (v == u"medium") {
                    q.m_minSize = 1024 * 1024;
                    q.m_maxSize = 128ll * 1024 * 1024;
                } else if (v == u"large") {
                    q.m_minSize = 128ll * 1024 * 1024;
                    q.m_maxSize = 1024ll * 1024 * 1024;
                } else if (v == u"huge") {
                    q.m_minSize = 1024ll * 1024 * 1024;
                } else if (v.contains(QStringLiteral(".."))) {
                    const QStringList p = v.split(QStringLiteral(".."));
                    if (p.size() == 2 && parseSize(p[0], &a) && parseSize(p[1], &b)) {
                        q.m_minSize = a;
                        q.m_maxSize = b;
                    } else {
                        fail(QStringLiteral("Не понял размер: %1").arg(val));
                    }
                } else if (v.startsWith(QStringLiteral(">=")) && parseSize(v.mid(2), &a)) {
                    q.m_minSize = a;
                } else if (v.startsWith(QStringLiteral("<=")) && parseSize(v.mid(2), &a)) {
                    q.m_maxSize = a;
                } else if (v.startsWith(u'>') && parseSize(v.mid(1), &a)) {
                    q.m_minSize = a + 1;
                } else if (v.startsWith(u'<') && parseSize(v.mid(1), &a)) {
                    q.m_maxSize = qMax<qint64>(0, a - 1);
                } else if (parseSize(v, &a)) {
                    q.m_minSize = q.m_maxSize = a;
                } else {
                    fail(QStringLiteral("Не понял размер: %1").arg(val));
                }
                continue;
            }
            if (key == u"date" || key == u"modified" || key == u"дата") {
                const QString v = val.toLower();
                const QDate today = QDate::currentDate();
                const qint64 tomorrow = QDateTime(today.addDays(1), QTime(0, 0)).toMSecsSinceEpoch();
                qint64 s1 = 0, e1 = 0, s2 = 0, e2 = 0;
                if (v == u"today" || v == u"сегодня") {
                    q.m_minTime = QDateTime(today, QTime(0, 0)).toMSecsSinceEpoch();
                    q.m_maxTime = tomorrow;
                } else if (v == u"yesterday" || v == u"вчера") {
                    q.m_minTime = QDateTime(today.addDays(-1), QTime(0, 0)).toMSecsSinceEpoch();
                    q.m_maxTime = QDateTime(today, QTime(0, 0)).toMSecsSinceEpoch();
                } else if (v == u"week" || v == u"неделя") {
                    q.m_minTime = QDateTime(today.addDays(-7), QTime(0, 0)).toMSecsSinceEpoch();
                } else if (v == u"month" || v == u"месяц") {
                    q.m_minTime = QDateTime(today.addMonths(-1), QTime(0, 0)).toMSecsSinceEpoch();
                } else if (v == u"year" || v == u"год") {
                    q.m_minTime = QDateTime(today.addYears(-1), QTime(0, 0)).toMSecsSinceEpoch();
                } else if (v.contains(QStringLiteral(".."))) {
                    const QStringList p = v.split(QStringLiteral(".."));
                    if (p.size() == 2 && parseDate(p[0], &s1, &e1) && parseDate(p[1], &s2, &e2)) {
                        q.m_minTime = s1;
                        q.m_maxTime = e2;
                    } else {
                        fail(QStringLiteral("Не понял дату: %1").arg(val));
                    }
                } else if (v.startsWith(QStringLiteral(">=")) && parseDate(v.mid(2), &s1, &e1)) {
                    q.m_minTime = s1;
                } else if (v.startsWith(QStringLiteral("<=")) && parseDate(v.mid(2), &s1, &e1)) {
                    q.m_maxTime = e1;
                } else if (v.startsWith(u'>') && parseDate(v.mid(1), &s1, &e1)) {
                    q.m_minTime = e1;
                } else if (v.startsWith(u'<') && parseDate(v.mid(1), &s1, &e1)) {
                    q.m_maxTime = s1;
                } else if (parseDate(v, &s1, &e1)) {
                    q.m_minTime = s1;
                    q.m_maxTime = e1;
                } else {
                    fail(QStringLiteral("Не понял дату: %1").arg(val));
                }
                continue;
            }
            if (key == u"name" || key == u"имя") {
                tok = val;
            }
            // Иначе двоеточие — часть имени (например «C:»), идём дальше.
        }

        if (tok.isEmpty())
            continue;

        // Маски: если есть * или ?, либо перечисление через ; |
        const bool wild = tok.contains(u'*') || tok.contains(u'?');
        const bool list = tok.contains(u';') || tok.contains(u'|');
        if (wild || list) {
            for (const QString &p : tok.split(QRegularExpression(QStringLiteral("[;|]")), Qt::SkipEmptyParts)) {
                const QString pat = (p.contains(u'*') || p.contains(u'?')) ? p : QStringLiteral("*%1*").arg(p);
                if (negate)
                    q.m_notGlobs << makeGlob(pat);
                else
                    q.m_globs << makeGlob(pat);
            }
        } else if (negate) {
            q.m_notWords << tok;
        } else {
            q.m_words << tok;
        }
    }

    q.m_empty = q.m_words.isEmpty() && q.m_globs.isEmpty() && q.m_regex.isEmpty() && q.m_exts.isEmpty()
                && q.m_notWords.isEmpty() && q.m_notGlobs.isEmpty() && q.m_kind == Any && q.m_minSize < 0
                && q.m_maxSize < 0 && q.m_minTime < 0 && q.m_maxTime < 0;
    return q;
}

bool SearchQuery::matches(QStringView name, bool isDir, qint64 size, qint64 mtimeMs) const
{
    if (m_kind == DirsOnly && !isDir)
        return false;
    if (m_kind == FilesOnly && isDir)
        return false;
    if (!m_exts.isEmpty() && (isDir || !extMatch(name)))
        return false;
    if (m_minSize >= 0 || m_maxSize >= 0) {
        if (isDir)
            return false;
        if (m_minSize >= 0 && size < m_minSize)
            return false;
        if (m_maxSize >= 0 && size > m_maxSize)
            return false;
    }
    if (m_minTime >= 0 && mtimeMs < m_minTime)
        return false;
    if (m_maxTime >= 0 && mtimeMs >= m_maxTime)
        return false;

    if (!m_globs.isEmpty()) {
        bool any = false;
        for (const Glob &g : m_globs) {
            if (globMatch(g, name)) {
                any = true;
                break;
            }
        }
        if (!any)
            return false;
    }
    for (const QString &w : m_words) {
        if (!name.contains(w, m_cs))
            return false;
    }
    for (const QString &w : m_notWords) {
        if (name.contains(w, m_cs))
            return false;
    }
    for (const Glob &g : m_notGlobs) {
        if (globMatch(g, name))
            return false;
    }
    if (!m_regex.isEmpty()) {
        const QString s = name.toString();
        for (const QRegularExpression &re : m_regex) {
            if (!re.match(s).hasMatch())
                return false;
        }
    }
    return true;
}

SearchQuery SearchQuery::cloneForThread() const
{
    SearchQuery q = *this;
    for (QRegularExpression &re : q.m_regex) {
        re = QRegularExpression(re.pattern(), re.patternOptions());
        re.optimize();
    }
    return q;
}
