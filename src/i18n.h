#pragma once

#include <QString>

// Перевод интерфейса. Исходные строки — русские; L("Текст") возвращает
// английский вариант, если выбран английский язык (словарь в i18n_en.inc).
enum class Lang { Ru, En };

namespace I18n {
void setLanguage(Lang lang);
Lang language();
Lang fromCode(const QString &code); // "ru" / "en"
QString code(Lang lang);
Lang systemDefault();
} // namespace I18n

QString L(const char *ru);
