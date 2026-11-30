#pragma once

#include <QString>

// Сравнение имён «как в Проводнике»: без учёта регистра, числа — по значению
// (file2 < file10). Не зависит от ICU/локали, одинаково в любом потоке.
inline int naturalCompare(const QString &a, const QString &b)
{
    const int na = int(a.size()), nb = int(b.size());
    int i = 0, j = 0;
    while (i < na && j < nb) {
        const QChar ca = a.at(i), cb = b.at(j);
        if (ca.isDigit() && cb.isDigit()) {
            // пропускаем ведущие нули, сравниваем длину, затем цифры
            int si = i, sj = j;
            while (si < na && a.at(si) == u'0')
                ++si;
            while (sj < nb && b.at(sj) == u'0')
                ++sj;
            int ei = si, ej = sj;
            while (ei < na && a.at(ei).isDigit())
                ++ei;
            while (ej < nb && b.at(ej).isDigit())
                ++ej;
            const int la = ei - si, lb = ej - sj;
            if (la != lb)
                return la < lb ? -1 : 1;
            for (int k = 0; k < la; ++k) {
                const int d = a.at(si + k).unicode() - b.at(sj + k).unicode();
                if (d != 0)
                    return d < 0 ? -1 : 1;
            }
            // равные числа: меньше нулей впереди — раньше
            if ((si - i) != (sj - j))
                return (si - i) < (sj - j) ? -1 : 1;
            i = ei;
            j = ej;
            continue;
        }
        const QChar la = ca.toCaseFolded(), lb = cb.toCaseFolded();
        if (la != lb)
            return la.unicode() < lb.unicode() ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < na || j < nb)
        return i < na ? 1 : -1;
    return QString::compare(a, b); // различаются только регистром
}
