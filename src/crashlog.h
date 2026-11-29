#pragma once

#include <QString>

// Журнал и отчёт о падении: explorer2.log рядом с программой (или рядом с settings.ini).
//  • все сообщения Qt (в том числе ASSERT отладочной сборки);
//  • при падении в Windows — код исключения и цепочка вызовов «модуль+смещение»;
//    если рядом есть addr2line (MinGW в PATH, как при запуске из Qt Creator) — с именами функций и строками;
//  • метка «программа работает»: если прошлый запуск не завершился нормально — crashedLastTime().
namespace CrashLog {
void install();            // как можно раньше в main()
QString logPath();
bool crashedLastTime();    // прошлый запуск упал (метка осталась)
void markCleanExit();      // при нормальном выходе
} // namespace CrashLog
