#pragma once

#include <QString>
#include <QStringView>
#include <QVector>
#include <QRegularExpression>

// Параметры поиска, которые задаются не текстом запроса, а переключателями.
struct SearchOptions
{
    bool recursive = true;      // искать во вложенных папках
    bool caseSensitive = false; // учитывать регистр
    bool includeHidden = true;  // скрытые файлы и папки
    bool searchArchives = true; // заглядывать внутрь архивов
};

// Разобранный поисковый запрос.
//
// Синтаксис (условия разделяются пробелами и объединяются через И):
//   отчёт              — имя содержит «отчёт»
//   "мой файл"         — фраза с пробелом
//   *.jpg  *.png       — маски; несколько масок объединяются через ИЛИ
//   *.jpg;*.png|*.gif  — то же в одном слове
//   ext:jpg,png        — по расширению
//   type:image         — по типу: image video audio doc archive code exe font folder file
//   re:^IMG_\d+        — регулярное выражение по имени (также /^IMG_\d+/)
//   size:>10mb  size:1k..5m  size:empty|small|large|huge
//   date:today|week|month|year  date:>2025-01-01  date:2024-01-01..2024-12-31
//   -tmp  -*.bak       — исключить
class SearchQuery
{
public:
    static SearchQuery parse(const QString &text, const SearchOptions &opt, QString *error = nullptr);

    bool isEmpty() const { return m_empty; }
    bool needsSize() const { return m_minSize >= 0 || m_maxSize >= 0; }
    bool needsTime() const { return m_minTime >= 0 || m_maxTime >= 0; }

    // Быстрая проверка. size и mtime (мс от эпохи) нужны, только если needsSize()/needsTime().
    bool matches(QStringView name, bool isDir, qint64 size, qint64 mtimeMs) const;

    // Каждый поток работает со своей копией, у регулярных выражений — свои объекты.
    SearchQuery cloneForThread() const;

private:
    struct Glob
    {
        enum Mode { All, Suffix, Prefix, Contains, Exact, General } mode = General;
        QString pattern; // исходная маска
        QString lit;     // литерал для быстрых режимов
    };

    static Glob makeGlob(const QString &pattern);
    bool globMatch(const Glob &g, QStringView name) const;
    bool extMatch(QStringView name) const;

    enum Kind { Any, FilesOnly, DirsOnly };

    bool m_empty = true;
    Kind m_kind = Any;
    Qt::CaseSensitivity m_cs = Qt::CaseInsensitive;
    QVector<QString> m_words;             // И
    QVector<Glob> m_globs;                // ИЛИ
    QVector<QRegularExpression> m_regex;  // И
    QVector<QString> m_exts;              // ИЛИ, без точки
    QVector<QString> m_notWords;
    QVector<Glob> m_notGlobs;
    qint64 m_minSize = -1, m_maxSize = -1;
    qint64 m_minTime = -1, m_maxTime = -1;
};

bool wildcardMatch(QStringView s, QStringView p, Qt::CaseSensitivity cs);
