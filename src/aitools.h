#pragma once

#include <QJsonObject>
#include <QString>
#include <QVector>

#include <functional>

// Инструменты для ИИ: одни и те же для встроенного чата и для MCP-сервера.
// Чтение (папки, файлы, поиск, состояние окон) выполняется сразу; изменения
// (запись, копирование, удаление, запуск) — по правилам из настроек:
// «только чтение», «спрашивать» или «разрешать всё».
namespace AiTools {

enum class Kind { Read, Modify };

struct Tool
{
    QString name;
    QString description;   // для модели (по-английски — так модели понимают лучше)
    QJsonObject schema;    // JSON Schema аргументов
    Kind kind = Kind::Read;
};

struct Result
{
    QString text;          // что увидит модель
    bool error = false;
};

// Подтверждение изменения: title — что хочет сделать ИИ, details — подробности;
// done(true) — разрешено
using Confirm = std::function<void(const QString &title, const QString &details, std::function<void(bool)> done)>;
using Done = std::function<void(const Result &)>;

enum class Policy { ReadOnly, Ask, AllowAll };
Policy policy(const QString &settingsKey); // "ai/permissions" или "mcp/permissions"
QString policyCode(Policy p);
Policy policyFromCode(const QString &code);

const QVector<Tool> &tools();
const Tool *find(const QString &name);
QVector<Tool> toolsFor(Policy p); // при «только чтение» изменяющие инструменты не показываются

// Выполнить инструмент. source — кто просит («Чат», «Claude Desktop»…) для окна подтверждения.
void call(const QString &name, const QJsonObject &args, Policy policy, const QString &source, const Confirm &confirm,
          const Done &done);

// Описание текущего состояния (активная папка, выделение) — для системной подсказки чата
QString contextSummary();

// Подтверждение отдельным окном (для MCP-клиентов)
void confirmWithDialog(const QString &source, const QString &title, const QString &details, std::function<void(bool)> done);

} // namespace AiTools
