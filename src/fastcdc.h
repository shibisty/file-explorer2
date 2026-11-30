#pragma once

// FastCDC — разбиение на чанки по содержимому (content-defined chunking), вариант 2020 года
// («rolling two bytes each time», нормализованное разбиение уровня 1).
// Алгоритм: Wen Xia et al., «FastCDC: a Fast and Efficient Content-Defined Chunking Approach
// for Data Deduplication» (USENIX ATC 2016) и «The Design of Fast Content-Defined Chunking for
// Data Deduplication Based Storage Systems» (IEEE TPDS 2020).
// Своя реализация: таблица GEAR — детерминированная (splitmix64), маски — по старшим битам.
// Границы чанков с другими реализациями не совпадают — и не должны: параметры записаны
// в каждом хранилище, а внутри него разбиение всегда одинаковое.

#include <array>
#include <cstddef>
#include <cstdint>

namespace FastCdc {

struct Params
{
    uint32_t minSize = 16 * 1024;
    uint32_t avgSize = 64 * 1024;
    uint32_t maxSize = 256 * 1024;
};

// Размер чанка под файл: мелкие файлы — мелкие чанки (лучше дедупликация), огромные —
// крупные (меньше записей). Выбирается один раз при включении истории и больше не меняется.
inline Params paramsForFileSize(int64_t size)
{
    uint32_t avg = 16 * 1024;
    while (avg < 4u * 1024 * 1024 && int64_t(avg) * 4096 < size)
        avg *= 2;
    return Params{avg / 4, avg, avg * 4};
}

namespace detail {

inline const std::array<uint64_t, 256> &gear()
{
    static const std::array<uint64_t, 256> table = [] {
        std::array<uint64_t, 256> t{};
        uint64_t x = 0x45585032u; // «EXP2» — затравка; менять нельзя, иначе разбиение изменится
        for (auto &v : t) {
            x += 0x9E3779B97F4A7C15ull;
            uint64_t z = x;
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            v = z ^ (z >> 31);
        }
        return t;
    }();
    return table;
}

inline uint64_t maskBits(unsigned bits)
{
    if (bits == 0)
        return 0;
    if (bits >= 63)
        bits = 63;
    return ((uint64_t(1) << bits) - 1) << (64 - bits); // старшие биты: зависят от последних 64 байт
}

inline unsigned log2u(uint32_t v)
{
    unsigned r = 0;
    while (v > 1) {
        v >>= 1;
        ++r;
    }
    return r;
}

} // namespace detail

// Длина первого чанка в data[0..len). len — сколько байт доступно (≥ maxSize, кроме хвоста файла).
inline size_t cut(const uint8_t *data, size_t len, const Params &p)
{
    if (len <= p.minSize)
        return len;
    size_t remaining = len > p.maxSize ? p.maxSize : len;
    size_t center = p.avgSize > remaining ? remaining : p.avgSize;
    const unsigned bits = detail::log2u(p.avgSize);
    const uint64_t maskS = detail::maskBits(bits + 1); // до среднего размера резать труднее
    const uint64_t maskL = detail::maskBits(bits - 1); // после — легче
    const uint64_t maskSls = maskS << 1, maskLls = maskL << 1;
    const auto &g = detail::gear();
    uint64_t hash = 0;
    size_t i = p.minSize / 2;
    for (; i < center / 2; ++i) {
        const size_t a = i * 2;
        hash = (hash << 2) + (g[data[a]] << 1);
        if (!(hash & maskSls))
            return a;
        hash += g[data[a + 1]];
        if (!(hash & maskS))
            return a + 1;
    }
    for (; i < remaining / 2; ++i) {
        const size_t a = i * 2;
        hash = (hash << 2) + (g[data[a]] << 1);
        if (!(hash & maskLls))
            return a;
        hash += g[data[a + 1]];
        if (!(hash & maskL))
            return a + 1;
    }
    return remaining;
}

} // namespace FastCdc
