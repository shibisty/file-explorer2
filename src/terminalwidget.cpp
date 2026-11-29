#include "terminalwidget.h"

#include "i18n.h"
#include "pty.h"
#include "uiutil.h"

#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QStandardPaths>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

namespace {
const QRgb kDefFg = qRgb(204, 204, 204);
const QRgb kDefBg = qRgb(12, 12, 12);

QVector<QRgb> buildPalette()
{
    // Схема Campbell (Windows Terminal) + стандартная палитра xterm-256
    QVector<QRgb> p = {qRgb(12, 12, 12),    qRgb(197, 15, 31),  qRgb(19, 161, 14),  qRgb(193, 156, 0),
                       qRgb(0, 55, 218),    qRgb(136, 23, 152), qRgb(58, 150, 221), qRgb(204, 204, 204),
                       qRgb(118, 118, 118), qRgb(231, 72, 86),  qRgb(22, 198, 12),  qRgb(249, 241, 165),
                       qRgb(59, 120, 255),  qRgb(180, 0, 158),  qRgb(97, 214, 214), qRgb(242, 242, 242)};
    const int levels[6] = {0, 95, 135, 175, 215, 255};
    for (int r = 0; r < 6; ++r)
        for (int g = 0; g < 6; ++g)
            for (int b = 0; b < 6; ++b)
                p << qRgb(levels[r], levels[g], levels[b]);
    for (int i = 0; i < 24; ++i)
        p << qRgb(8 + 10 * i, 8 + 10 * i, 8 + 10 * i);
    return p;
}

QFont terminalFont()
{
    QFont f;
    const QStringList fams = QFontDatabase::families();
    for (const char *name : {"Cascadia Mono", "Cascadia Code", "Consolas", "JetBrains Mono", "DejaVu Sans Mono", "Liberation Mono"}) {
        if (fams.contains(QString::fromLatin1(name))) {
            f.setFamily(QString::fromLatin1(name));
            break;
        }
    }
    f.setStyleHint(QFont::Monospace);
    f.setFixedPitch(true);
    f.setPointSizeF(10.5);
    return f;
}
} // namespace

TerminalWidget::TerminalWidget(QWidget *parent)
    : QAbstractScrollArea(parent)
    , m_palette(buildPalette())
{
    setFont(terminalFont());
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled);
    setFrameShape(QFrame::NoFrame);
    viewport()->setCursor(Qt::IBeamCursor);
    viewport()->setAutoFillBackground(false);
    verticalScrollBar()->setRange(0, 0);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    updateFontMetrics();
    resizeScreen(80, 24);
}

TerminalWidget::~TerminalWidget()
{
    if (m_pty)
        m_pty->terminate();
}

void TerminalWidget::updateFontMetrics()
{
    const QFontMetrics fm(font());
    m_cw = qMax(1, fm.horizontalAdvance(QLatin1Char('M')));
    m_ch = qMax(1, fm.height());
    m_ascent = fm.ascent();
}

bool TerminalWidget::start(const QString &program, const QStringList &args, const QString &cwd, bool elevated, QString *err)
{
    if (m_pty) {
        m_pty->terminate();
        m_pty->deleteLater();
    }
    m_pty = new PtyProcess(this);
    connect(m_pty, &PtyProcess::output, this, &TerminalWidget::feed);
    connect(m_pty, &PtyProcess::finished, this, &TerminalWidget::finished);
    const int cols = qMax(20, viewport()->width() / m_cw);
    const int rows = qMax(5, viewport()->height() / m_ch);
    resizeScreen(cols, rows);
    return m_pty->start(program, args, cwd, cols, rows, elevated, err);
}

bool TerminalWidget::isRunning() const
{
    return m_pty && m_pty->isRunning();
}

void TerminalWidget::sendText(const QString &text)
{
    if (m_pty)
        m_pty->write(text.toUtf8());
}

void TerminalWidget::reply(const QByteArray &s)
{
    if (m_pty)
        m_pty->write(s);
}

// ---------------------------------------------------------------- разбор вывода

void TerminalWidget::feed(const QByteArray &data)
{
    const QString s = m_decoder.decode(data);
    for (int i = 0; i < s.size(); ++i) {
        char32_t c = s[i].unicode();
        if (QChar::isHighSurrogate(c) && i + 1 < s.size() && s[i + 1].isLowSurrogate()) {
            c = QChar::surrogateToUcs4(s[i], s[i + 1]);
            ++i;
        }
        switch (m_state) {
        case Ground:
            if (c == 0x1b) {
                m_state = Escape;
                m_seq.clear();
            } else if (c < 0x20 || c == 0x7f) {
                control(c);
            } else {
                putChar(c);
            }
            break;
        case Escape:
            m_state = Ground;
            switch (c) {
            case '[': m_state = Csi; m_seq.clear(); break;
            case ']': m_state = Osc; m_seq.clear(); break;
            case '(': case ')': case '*': case '+': case '#': case '%': m_state = EscIntermediate; break;
            case '7': m_savedCx = m_cx; m_savedCy = m_cy; m_savedAttr = m_attr; break;
            case '8': m_cx = m_savedCx; m_cy = m_savedCy; m_attr = m_savedAttr; m_pendingWrap = false; break;
            case 'D': lineFeed(); break;
            case 'E': m_cx = 0; lineFeed(); break;
            case 'M':
                if (m_cy == m_top)
                    scrollDown(m_top, m_bottom, 1);
                else if (m_cy > 0)
                    --m_cy;
                break;
            case 'c':
                m_attr = Attr();
                m_top = 0;
                m_bottom = m_rows - 1;
                m_cx = m_cy = 0;
                eraseInDisplay(2);
                break;
            default: break;
            }
            break;
        case EscIntermediate:
            m_state = Ground;
            break;
        case Csi:
            if (c >= 0x40 && c <= 0x7e) {
                m_state = Ground;
                csi(QChar(char16_t(c)), m_seq);
            } else if (c == 0x1b) {
                m_state = Escape;
            } else if (c < 0x20) {
                control(c);
            } else if (m_seq.size() < 256) {
                m_seq += QChar(char16_t(c));
            }
            break;
        case Osc:
            if (c == 0x07) {
                m_state = Ground;
                if (m_seq.startsWith(QStringLiteral("0;")) || m_seq.startsWith(QStringLiteral("2;")))
                    emit titleChanged(m_seq.mid(2));
            } else if (c == 0x1b) {
                m_state = OscEsc;
            } else if (m_seq.size() < 4096) {
                m_seq += QString::fromUcs4(&c, 1);
            }
            break;
        case OscEsc:
            m_state = Ground;
            if (c == '\\' && (m_seq.startsWith(QStringLiteral("0;")) || m_seq.startsWith(QStringLiteral("2;"))))
                emit titleChanged(m_seq.mid(2));
            break;
        }
    }
    scheduleUpdate();
}

void TerminalWidget::control(char32_t c)
{
    switch (c) {
    case '\r': m_cx = 0; m_pendingWrap = false; break;
    case '\n': case '\v': case '\f': lineFeed(); break;
    case '\b':
        if (m_cx > 0)
            --m_cx;
        m_pendingWrap = false;
        break;
    case '\t': m_cx = qMin(m_cols - 1, (m_cx / 8 + 1) * 8); break;
    default: break;
    }
}

void TerminalWidget::putChar(char32_t c)
{
    if (m_pendingWrap && m_autoWrap) {
        m_cx = 0;
        lineFeed();
    }
    m_pendingWrap = false;
    Cell &cell = m_screen[m_cy][m_cx];
    cell.ch = c;
    cell.attr = m_attr;
    if (m_cx >= m_cols - 1)
        m_pendingWrap = true;
    else
        ++m_cx;
}

void TerminalWidget::lineFeed()
{
    m_pendingWrap = false;
    if (m_cy == m_bottom)
        scrollUp(m_top, m_bottom, 1);
    else if (m_cy < m_rows - 1)
        ++m_cy;
}

void TerminalWidget::scrollUp(int top, int bottom, int n)
{
    Attr blankAttr;
    blankAttr.bg = m_attr.bg;
    blankAttr.defBg = m_attr.defBg;
    for (int i = 0; i < n; ++i) {
        Line l = m_screen.takeAt(top);
        if (top == 0 && !m_alt) {
            m_history.push_back(l);
            if (int(m_history.size()) > m_maxHistory) {
                m_history.pop_front();
                // Выделение смещается вместе с историей
                if (m_selStart.y() >= 0) {
                    m_selStart.ry()--;
                    m_selEnd.ry()--;
                }
            }
        }
        m_screen.insert(bottom, Line(m_cols, Cell{U' ', blankAttr}));
    }
    updateScrollBar();
}

void TerminalWidget::scrollDown(int top, int bottom, int n)
{
    Attr blankAttr;
    blankAttr.bg = m_attr.bg;
    blankAttr.defBg = m_attr.defBg;
    for (int i = 0; i < n; ++i) {
        m_screen.removeAt(bottom);
        m_screen.insert(top, Line(m_cols, Cell{U' ', blankAttr}));
    }
}

void TerminalWidget::eraseInLine(int mode)
{
    Attr a;
    a.bg = m_attr.bg;
    a.defBg = m_attr.defBg;
    Line &l = m_screen[m_cy];
    const int from = mode == 0 ? m_cx : 0;
    const int to = mode == 1 ? m_cx : m_cols - 1;
    for (int x = from; x <= to && x < m_cols; ++x)
        l[x] = Cell{U' ', a};
}

void TerminalWidget::eraseInDisplay(int mode)
{
    Attr a;
    a.bg = m_attr.bg;
    a.defBg = m_attr.defBg;
    if (mode == 3) {
        m_history.clear();
        updateScrollBar();
        return;
    }
    for (int y = 0; y < m_rows; ++y) {
        if ((mode == 0 && y < m_cy) || (mode == 1 && y > m_cy))
            continue;
        if (y == m_cy && mode != 2) {
            eraseInLine(mode == 0 ? 0 : 1);
            continue;
        }
        m_screen[y].fill(Cell{U' ', a});
    }
}

void TerminalWidget::csi(QChar final, const QString &rawParams)
{
    QString params = rawParams;
    const bool priv = params.startsWith(u'?');
    const bool gt = params.startsWith(u'>');
    if (priv || gt || params.startsWith(u'='))
        params.remove(0, 1);
    params.replace(u':', u';');
    QVector<int> p;
    for (const QString &s : params.split(u';'))
        p << s.toInt();
    const auto arg = [&](int i, int def) { return i < p.size() && p[i] > 0 ? p[i] : def; };
    m_pendingWrap = false;

    switch (final.unicode()) {
    case 'A': m_cy = qMax(m_cy >= m_top ? m_top : 0, m_cy - arg(0, 1)); break;
    case 'B': m_cy = qMin(m_cy <= m_bottom ? m_bottom : m_rows - 1, m_cy + arg(0, 1)); break;
    case 'C': case 'a': m_cx = qMin(m_cols - 1, m_cx + arg(0, 1)); break;
    case 'D': m_cx = qMax(0, m_cx - arg(0, 1)); break;
    case 'E': m_cx = 0; m_cy = qMin(m_rows - 1, m_cy + arg(0, 1)); break;
    case 'F': m_cx = 0; m_cy = qMax(0, m_cy - arg(0, 1)); break;
    case 'G': case '`': m_cx = qBound(0, arg(0, 1) - 1, m_cols - 1); break;
    case 'H': case 'f':
        m_cy = qBound(0, arg(0, 1) - 1 + (m_origin ? m_top : 0), m_rows - 1);
        m_cx = qBound(0, arg(1, 1) - 1, m_cols - 1);
        break;
    case 'd': m_cy = qBound(0, arg(0, 1) - 1, m_rows - 1); break;
    case 'J': eraseInDisplay(p.value(0)); break;
    case 'K': eraseInLine(p.value(0)); break;
    case 'L':
        if (m_cy >= m_top && m_cy <= m_bottom)
            scrollDown(m_cy, m_bottom, qMin(arg(0, 1), m_bottom - m_cy + 1));
        break;
    case 'M':
        if (m_cy >= m_top && m_cy <= m_bottom) {
            const int n = qMin(arg(0, 1), m_bottom - m_cy + 1);
            for (int i = 0; i < n; ++i) {
                m_screen.removeAt(m_cy);
                m_screen.insert(m_bottom, Line(m_cols));
            }
        }
        break;
    case 'P': {
        Line &l = m_screen[m_cy];
        const int n = qMin(arg(0, 1), m_cols - m_cx);
        l.remove(m_cx, n);
        l.append(Line(n));
        break;
    }
    case '@': {
        Line &l = m_screen[m_cy];
        const int n = qMin(arg(0, 1), m_cols - m_cx);
        l.insert(m_cx, n, Cell());
        l.resize(m_cols);
        break;
    }
    case 'X': {
        Line &l = m_screen[m_cy];
        Attr a;
        a.bg = m_attr.bg;
        a.defBg = m_attr.defBg;
        for (int x = m_cx; x < qMin(m_cols, m_cx + arg(0, 1)); ++x)
            l[x] = Cell{U' ', a};
        break;
    }
    case 'S': scrollUp(m_top, m_bottom, arg(0, 1)); break;
    case 'T': if (!gt) scrollDown(m_top, m_bottom, arg(0, 1)); break;
    case 'm': if (!gt) sgr(p); break;
    case 'r':
        m_top = qBound(0, arg(0, 1) - 1, m_rows - 1);
        m_bottom = qBound(m_top, arg(1, m_rows) - 1, m_rows - 1);
        m_cx = 0;
        m_cy = m_origin ? m_top : 0;
        break;
    case 's': if (!priv) { m_savedCx = m_cx; m_savedCy = m_cy; } break;
    case 'u': m_cx = m_savedCx; m_cy = m_savedCy; break;
    case 'h':
    case 'l': {
        const bool on = final == u'h';
        if (!priv)
            break;
        for (int mode : std::as_const(p)) {
            switch (mode) {
            case 1: m_appCursor = on; break;
            case 6: m_origin = on; m_cx = 0; m_cy = on ? m_top : 0; break;
            case 7: m_autoWrap = on; break;
            case 25: m_cursorVisible = on; break;
            case 47: case 1047: setAltScreen(on); break;
            case 1049:
                if (on) {
                    m_savedCx = m_cx;
                    m_savedCy = m_cy;
                    setAltScreen(true);
                    eraseInDisplay(2);
                } else {
                    setAltScreen(false);
                    m_cx = m_savedCx;
                    m_cy = m_savedCy;
                }
                break;
            case 2004: m_bracketedPaste = on; break;
            default: break;
            }
        }
        break;
    }
    case 'n':
        if (p.value(0) == 6)
            reply("\x1b[" + QByteArray::number(m_cy + 1) + ';' + QByteArray::number(m_cx + 1) + 'R');
        else if (p.value(0) == 5)
            reply("\x1b[0n");
        break;
    case 'c':
        reply(gt ? QByteArray("\x1b[>0;10;1c") : QByteArray("\x1b[?1;2c"));
        break;
    default: break;
    }
    m_cx = qBound(0, m_cx, m_cols - 1);
    m_cy = qBound(0, m_cy, m_rows - 1);
}

void TerminalWidget::sgr(const QVector<int> &p)
{
    if (p.isEmpty()) {
        m_attr = Attr();
        return;
    }
    for (int i = 0; i < p.size(); ++i) {
        const int v = p[i];
        if (v == 0) {
            m_attr = Attr();
        } else if (v == 1) {
            m_attr.bold = true;
        } else if (v == 3) {
            m_attr.italic = true;
        } else if (v == 4) {
            m_attr.underline = true;
        } else if (v == 7) {
            m_attr.inverse = true;
        } else if (v == 22) {
            m_attr.bold = false;
        } else if (v == 23) {
            m_attr.italic = false;
        } else if (v == 24) {
            m_attr.underline = false;
        } else if (v == 27) {
            m_attr.inverse = false;
        } else if (v >= 30 && v <= 37) {
            m_attr.fg = m_palette[v - 30];
            m_attr.defFg = false;
        } else if (v >= 90 && v <= 97) {
            m_attr.fg = m_palette[v - 90 + 8];
            m_attr.defFg = false;
        } else if (v == 39) {
            m_attr.defFg = true;
        } else if (v >= 40 && v <= 47) {
            m_attr.bg = m_palette[v - 40];
            m_attr.defBg = false;
        } else if (v >= 100 && v <= 107) {
            m_attr.bg = m_palette[v - 100 + 8];
            m_attr.defBg = false;
        } else if (v == 49) {
            m_attr.defBg = true;
        } else if (v == 38 || v == 48) {
            QRgb c = 0;
            bool ok = false;
            if (i + 2 < p.size() && p[i + 1] == 5) {
                c = m_palette.value(qBound(0, p[i + 2], 255));
                ok = true;
                i += 2;
            } else if (i + 4 < p.size() && p[i + 1] == 2) {
                c = qRgb(p[i + 2], p[i + 3], p[i + 4]);
                ok = true;
                i += 4;
            }
            if (ok) {
                if (v == 38) {
                    m_attr.fg = c;
                    m_attr.defFg = false;
                } else {
                    m_attr.bg = c;
                    m_attr.defBg = false;
                }
            }
        }
    }
}

void TerminalWidget::setAltScreen(bool on)
{
    if (on == m_alt)
        return;
    if (on) {
        m_savedMain = m_screen;
        m_screen = QVector<Line>(m_rows, Line(m_cols));
    } else {
        m_screen = m_savedMain;
        m_savedMain.clear();
        resizeScreen(m_cols, m_rows);
    }
    m_alt = on;
    updateScrollBar();
}

void TerminalWidget::resizeScreen(int cols, int rows)
{
    cols = qMax(2, cols);
    rows = qMax(2, rows);
    if (m_screen.isEmpty())
        m_screen = QVector<Line>(rows, Line(cols));
    for (Line &l : m_screen)
        l.resize(cols);
    while (m_screen.size() > rows) {
        // Лишние строки сверху уходят в историю, если курсор ниже
        if (m_cy > 0) {
            if (!m_alt)
                m_history.push_back(m_screen.first());
            m_screen.removeFirst();
            --m_cy;
        } else {
            m_screen.removeLast();
        }
    }
    while (m_screen.size() < rows)
        m_screen.append(Line(cols));
    m_cols = cols;
    m_rows = rows;
    m_top = 0;
    m_bottom = rows - 1;
    m_cx = qBound(0, m_cx, cols - 1);
    m_cy = qBound(0, m_cy, rows - 1);
    updateScrollBar();
}

void TerminalWidget::updateScrollBar()
{
    QScrollBar *sb = verticalScrollBar();
    const bool atBottom = sb->value() == sb->maximum();
    sb->setRange(0, m_alt ? 0 : int(m_history.size()));
    sb->setPageStep(m_rows);
    sb->setSingleStep(1);
    if (atBottom)
        sb->setValue(sb->maximum());
}

void TerminalWidget::scheduleUpdate()
{
    if (m_updatePending)
        return;
    m_updatePending = true;
    QTimer::singleShot(10, this, [this] {
        m_updatePending = false;
        viewport()->update();
    });
}

// ---------------------------------------------------------------- отрисовка

const TerminalWidget::Line &TerminalWidget::lineAt(int absRow) const
{
    static const Line empty;
    const int hist = m_alt ? 0 : int(m_history.size());
    if (absRow < hist)
        return m_history[size_t(absRow)];
    const int r = absRow - hist;
    return r >= 0 && r < m_screen.size() ? m_screen[r] : empty;
}

QRgb TerminalWidget::color(const Attr &a, bool fg) const
{
    QRgb f = a.defFg ? kDefFg : a.fg;
    QRgb b = a.defBg ? kDefBg : a.bg;
    if (a.bold && !a.defFg) {
        for (int i = 0; i < 8; ++i) {
            if (m_palette[i] == f) {
                f = m_palette[i + 8];
                break;
            }
        }
    } else if (a.bold && a.defFg) {
        f = qRgb(242, 242, 242);
    }
    if (a.inverse)
        std::swap(f, b);
    return fg ? f : b;
}

void TerminalWidget::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    p.fillRect(viewport()->rect(), QColor(kDefBg));
    const int first = verticalScrollBar()->value();
    const int hist = m_alt ? 0 : int(m_history.size());

    QPoint s = m_selStart, e = m_selEnd;
    if (s.y() > e.y() || (s.y() == e.y() && s.x() > e.x()))
        std::swap(s, e);
    const bool haveSel = m_selStart.y() >= 0 && m_selStart != m_selEnd;
    const auto selected = [&](int row, int col) {
        if (!haveSel)
            return false;
        if (row < s.y() || row > e.y())
            return false;
        if (row == s.y() && col < s.x())
            return false;
        if (row == e.y() && col >= e.x())
            return false;
        return true;
    };

    QFont normal = font();
    QFont bold = font();
    bold.setBold(true);
    for (int r = 0; r < m_rows; ++r) {
        const int abs = first + r;
        const Line &line = lineAt(abs);
        const int y = r * m_ch;
        int x = 0;
        while (x < line.size()) {
            const Attr a = line[x].attr;
            const bool sel = selected(abs, x);
            int end = x + 1;
            while (end < line.size() && line[end].attr == a && selected(abs, end) == sel)
                ++end;
            QRgb fg = color(a, true), bg = color(a, false);
            if (sel) {
                bg = qRgb(38, 79, 120);
                fg = qRgb(255, 255, 255);
            }
            if (bg != kDefBg)
                p.fillRect(QRect(x * m_cw, y, (end - x) * m_cw, m_ch), QColor(bg));
            QString text;
            bool blank = true;
            for (int i = x; i < end; ++i) {
                const char32_t ch = line[i].ch;
                if (ch != U' ')
                    blank = false;
                text += QString::fromUcs4(&ch, 1);
            }
            if (!blank) {
                p.setFont(a.bold ? bold : normal);
                p.setPen(QColor(fg));
                // По символу на клетку — сетка не «плывёт» при смешанных шрифтах
                for (int i = x; i < end; ++i) {
                    const char32_t ch = line[i].ch;
                    if (ch != U' ')
                        p.drawText(i * m_cw, y + m_ascent, QString::fromUcs4(&ch, 1));
                }
                if (a.underline)
                    p.drawLine(x * m_cw, y + m_ch - 1, end * m_cw, y + m_ch - 1);
            }
            x = end;
        }
    }

    // Курсор
    const int cursorAbs = hist + m_cy;
    if (m_cursorVisible && cursorAbs >= first && cursorAbs < first + m_rows) {
        const QRect rc((m_cx)*m_cw, (cursorAbs - first) * m_ch, m_cw, m_ch);
        if (hasFocus()) {
            p.fillRect(rc, QColor(kDefFg));
            const char32_t ch = m_screen[m_cy][m_cx].ch;
            if (ch != U' ') {
                p.setPen(QColor(kDefBg));
                p.setFont(normal);
                p.drawText(rc.x(), rc.y() + m_ascent, QString::fromUcs4(&ch, 1));
            }
        } else {
            p.setPen(QColor(kDefFg));
            p.drawRect(rc.adjusted(0, 0, -1, -1));
        }
    }
}

void TerminalWidget::resizeEvent(QResizeEvent *e)
{
    QAbstractScrollArea::resizeEvent(e);
    const int cols = qMax(20, viewport()->width() / m_cw);
    const int rows = qMax(3, viewport()->height() / m_ch);
    if (cols != m_cols || rows != m_rows) {
        resizeScreen(cols, rows);
        if (m_pty)
            m_pty->resize(cols, rows);
    }
}

// ---------------------------------------------------------------- ввод

bool TerminalWidget::event(QEvent *e)
{
    if (e->type() == QEvent::ShortcutOverride) {
        // Сочетания окна не должны отнимать клавиши у оболочки (Ctrl+L, Ctrl+W, Ctrl+E, F5…)
        auto *ke = static_cast<QKeyEvent *>(e);
        const int k = ke->key();
        const auto mods = ke->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
        const bool keep = (k == Qt::Key_Tab && mods & Qt::ControlModifier) || k == Qt::Key_Backtab || k == Qt::Key_F6
                          || (k == Qt::Key_QuoteLeft && mods == Qt::ControlModifier);
        if (!keep) {
            e->accept();
            return true;
        }
    }
    return QAbstractScrollArea::event(e);
}

void TerminalWidget::keyPressEvent(QKeyEvent *e)
{
    const auto mods = e->modifiers();
    const bool ctrl = mods & Qt::ControlModifier;
    const bool shift = mods & Qt::ShiftModifier;
    const bool alt = mods & Qt::AltModifier;
    const int key = e->key();

    if ((ctrl && shift && key == Qt::Key_C) || (ctrl && key == Qt::Key_Insert)) {
        copySelection();
        return;
    }
    if ((ctrl && key == Qt::Key_V) || (shift && key == Qt::Key_Insert)) {
        paste();
        return;
    }
    if (ctrl && key == Qt::Key_C && m_selStart.y() >= 0 && m_selStart != m_selEnd) {
        copySelection();
        m_selStart = m_selEnd = QPoint(-1, -1);
        viewport()->update();
        return;
    }
    if (shift && (key == Qt::Key_PageUp || key == Qt::Key_PageDown)) {
        verticalScrollBar()->setValue(verticalScrollBar()->value() + (key == Qt::Key_PageUp ? -m_rows : m_rows));
        return;
    }

    const int mod = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (ctrl ? 4 : 0);
    QByteArray out;
    const auto cursorKey = [&](char c) {
        if (mod > 1)
            out = "\x1b[1;" + QByteArray::number(mod) + c;
        else
            out = (m_appCursor ? QByteArray("\x1bO") : QByteArray("\x1b[")) + c;
    };
    const auto tilde = [&](int n) {
        out = "\x1b[" + QByteArray::number(n) + (mod > 1 ? ";" + QByteArray::number(mod) : QByteArray()) + '~';
    };
    switch (key) {
    case Qt::Key_Up: cursorKey('A'); break;
    case Qt::Key_Down: cursorKey('B'); break;
    case Qt::Key_Right: cursorKey('C'); break;
    case Qt::Key_Left: cursorKey('D'); break;
    case Qt::Key_Home: cursorKey('H'); break;
    case Qt::Key_End: cursorKey('F'); break;
    case Qt::Key_Insert: tilde(2); break;
    case Qt::Key_Delete: tilde(3); break;
    case Qt::Key_PageUp: tilde(5); break;
    case Qt::Key_PageDown: tilde(6); break;
    case Qt::Key_F1: out = "\x1bOP"; break;
    case Qt::Key_F2: out = "\x1bOQ"; break;
    case Qt::Key_F3: out = "\x1bOR"; break;
    case Qt::Key_F4: out = "\x1bOS"; break;
    case Qt::Key_F5: tilde(15); break;
    case Qt::Key_F6: tilde(17); break;
    case Qt::Key_F7: tilde(18); break;
    case Qt::Key_F8: tilde(19); break;
    case Qt::Key_F9: tilde(20); break;
    case Qt::Key_F10: tilde(21); break;
    case Qt::Key_F11: tilde(23); break;
    case Qt::Key_F12: tilde(24); break;
    case Qt::Key_Return:
    case Qt::Key_Enter: out = "\r"; break;
    case Qt::Key_Backspace: out = ctrl ? "\x08" : "\x7f"; break;
    case Qt::Key_Tab: out = "\t"; break;
    case Qt::Key_Backtab: out = "\x1b[Z"; break;
    case Qt::Key_Escape: out = "\x1b"; break;
    default:
        if (ctrl && key >= Qt::Key_A && key <= Qt::Key_Z) {
            out = QByteArray(1, char(key - Qt::Key_A + 1));
        } else if (ctrl && key == Qt::Key_Space) {
            out = QByteArray(1, '\0');
        } else if (ctrl && key == Qt::Key_BracketLeft) {
            out = "\x1b";
        } else if (ctrl && key == Qt::Key_Backslash) {
            out = "\x1c";
        } else if (ctrl && key == Qt::Key_BracketRight) {
            out = "\x1d";
        } else {
            out = e->text().toUtf8();
        }
        if (alt && !out.isEmpty() && !ctrl)
            out.prepend('\x1b');
        break;
    }
    if (out.isEmpty())
        return;
    if (m_pty)
        m_pty->write(out);
    m_selStart = m_selEnd = QPoint(-1, -1);
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

void TerminalWidget::inputMethodEvent(QInputMethodEvent *e)
{
    if (!e->commitString().isEmpty() && m_pty)
        m_pty->write(e->commitString().toUtf8());
    e->accept();
}

QVariant TerminalWidget::inputMethodQuery(Qt::InputMethodQuery q) const
{
    if (q == Qt::ImCursorRectangle)
        return QRect(m_cx * m_cw, m_cy * m_ch, m_cw, m_ch);
    return QAbstractScrollArea::inputMethodQuery(q);
}

QPoint TerminalWidget::cellAt(const QPoint &pos) const
{
    const int col = qBound(0, (pos.x() + m_cw / 2) / m_cw, m_cols);
    const int row = verticalScrollBar()->value() + qBound(0, pos.y() / m_ch, m_rows - 1);
    return {col, row};
}

void TerminalWidget::mousePressEvent(QMouseEvent *e)
{
    setFocus();
    if (e->button() == Qt::LeftButton) {
        m_selStart = m_selEnd = cellAt(e->position().toPoint());
        m_selecting = true;
        viewport()->update();
    } else if (e->button() == Qt::RightButton) {
        // Как в консоли Windows: есть выделение — копировать, нет — вставить
        if (m_selStart.y() >= 0 && m_selStart != m_selEnd) {
            copySelection();
            m_selStart = m_selEnd = QPoint(-1, -1);
            viewport()->update();
        } else {
            paste();
        }
    }
}

void TerminalWidget::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_selecting)
        return;
    m_selEnd = cellAt(e->position().toPoint());
    viewport()->update();
}

void TerminalWidget::mouseReleaseEvent(QMouseEvent *)
{
    m_selecting = false;
}

void TerminalWidget::mouseDoubleClickEvent(QMouseEvent *e)
{
    const QPoint c = cellAt(e->position().toPoint());
    const Line &l = lineAt(c.y());
    const auto isWord = [&](int x) {
        if (x < 0 || x >= l.size())
            return false;
        const char32_t ch = l[x].ch;
        return ch != U' ' && ch != U'"' && ch != U'\'' && ch != U'(' && ch != U')' && ch != U'<' && ch != U'>';
    };
    int a = qMin(c.x(), int(l.size()) - 1), b = a;
    while (isWord(a - 1))
        --a;
    while (isWord(b))
        ++b;
    m_selStart = QPoint(a, c.y());
    m_selEnd = QPoint(b, c.y());
    viewport()->update();
}

void TerminalWidget::wheelEvent(QWheelEvent *e)
{
    const int steps = e->angleDelta().y() / 40;
    verticalScrollBar()->setValue(verticalScrollBar()->value() - steps);
}

QString TerminalWidget::selectedText() const
{
    if (m_selStart.y() < 0 || m_selStart == m_selEnd)
        return {};
    QPoint s = m_selStart, e = m_selEnd;
    if (s.y() > e.y() || (s.y() == e.y() && s.x() > e.x()))
        std::swap(s, e);
    QStringList lines;
    for (int row = s.y(); row <= e.y(); ++row) {
        const Line &l = lineAt(row);
        const int from = row == s.y() ? s.x() : 0;
        const int to = row == e.y() ? e.x() : int(l.size());
        QString text;
        for (int x = from; x < to && x < l.size(); ++x) {
            const char32_t ch = l[x].ch;
            text += QString::fromUcs4(&ch, 1);
        }
        while (text.endsWith(u' '))
            text.chop(1);
        lines << text;
    }
    return lines.join(QStringLiteral("\r\n"));
}

void TerminalWidget::copySelection()
{
    const QString t = selectedText();
    if (!t.isEmpty())
        QApplication::clipboard()->setText(t);
}

void TerminalWidget::paste()
{
    QString t = QApplication::clipboard()->text();
    if (t.isEmpty() || !m_pty)
        return;
    t.replace(QStringLiteral("\r\n"), QStringLiteral("\r"));
    t.replace(u'\n', u'\r');
    QByteArray data = t.toUtf8();
    if (m_bracketedPaste)
        data = "\x1b[200~" + data + "\x1b[201~";
    m_pty->write(data);
}

// ---------------------------------------------------------------- панель

namespace {
QString findPowerShell()
{
    const QString pwsh = QStandardPaths::findExecutable(QStringLiteral("pwsh"));
    if (!pwsh.isEmpty())
        return pwsh;
    const QString sys = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows"))
                        + QStringLiteral("\\System32\\WindowsPowerShell\\v1.0\\powershell.exe");
    return QFileInfo::exists(sys) ? sys : QStringLiteral("powershell.exe");
}
} // namespace

TerminalPanel::TerminalPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    auto *bar = new QWidget(this);
    auto *bl = new QHBoxLayout(bar);
    bl->setContentsMargins(6, 2, 2, 2);
    m_title = new QLabel(bar);
    bl->addWidget(m_title, 1);

    m_menuBtn = new QToolButton(bar);
    m_menuBtn->setText(L("Оболочка"));
    m_menuBtn->setAutoRaise(true);
    m_menuBtn->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(m_menuBtn);
#ifdef Q_OS_WIN
    const struct { Shell s; bool admin; } shells[] = {{Cmd, false}, {PowerShell, false}, {Cmd, true}, {PowerShell, true}};
#else
    const struct { Shell s; bool admin; } shells[] = {{Bash, false}};
#endif
    for (const auto &sh : shells) {
        const Shell s = sh.s;
        const bool admin = sh.admin;
        menu->addAction(shellName(s, admin), this, [this, s, admin] { restart(s, admin, QString()); });
    }
    m_menuBtn->setMenu(menu);
    bl->addWidget(m_menuBtn);

    auto *sync = new QToolButton(bar);
    sync->setText(L("Перейти в открытую папку"));
    sync->setAutoRaise(true);
    connect(sync, &QToolButton::clicked, this, &TerminalPanel::syncRequested);
    bl->addWidget(sync);

    auto *close = new QToolButton(bar);
    close->setIcon(glyphIcon(0xE711, QStyle::SP_TitleBarCloseButton));
    close->setAutoRaise(true);
    close->setToolTip(L("Закрыть терминал (Ctrl+`)"));
    connect(close, &QToolButton::clicked, this, &TerminalPanel::closeRequested);
    bl->addWidget(close);
    lay->addWidget(bar);

    m_term = new TerminalWidget(this);
    lay->addWidget(m_term, 1);
    connect(m_term, &TerminalWidget::finished, this, [this](int code) {
        const QByteArray msg = "\r\n\x1b[90m" + L("[Процесс завершён с кодом %1]").arg(code).toUtf8() + "\x1b[0m\r\n";
        m_term->writeLocal(msg);
    });
}

QString TerminalPanel::shellName(Shell s, bool elevated)
{
    QString n;
    switch (s) {
    case Cmd: n = QStringLiteral("CMD"); break;
    case PowerShell: n = QStringLiteral("PowerShell"); break;
    case Bash: n = QStringLiteral("Shell"); break;
    case Ssh: n = QStringLiteral("SSH"); break;
    }
    return elevated ? n + u' ' + L("(администратор)") : n;
}

void TerminalPanel::startShell(Shell shell, bool elevated, const QString &cwd)
{
    restart(shell, elevated, cwd);
}

void TerminalPanel::restart(Shell shell, bool elevated, const QString &cwd)
{
    m_shell = shell;
    m_elevated = elevated;
    QString program;
    QStringList args;
    switch (shell) {
    case Cmd: program = qEnvironmentVariable("ComSpec", QStringLiteral("cmd.exe")); break;
    case PowerShell: program = findPowerShell(); args << QStringLiteral("-NoLogo"); break;
    case Bash: program = qEnvironmentVariable("SHELL", QStringLiteral("/bin/bash")); break;
    case Ssh: return;
    }
    m_title->setText(shellName(shell, elevated));
    QString err;
    const QString dir = cwd.isEmpty() ? QDir::homePath() : cwd;
    if (!m_term->start(program, args, dir, elevated, &err)) {
        const QByteArray msg = "\x1b[91m" + err.toUtf8() + "\x1b[0m\r\n";
        m_term->writeLocal(msg);
    }
    m_term->setFocus();
}

void TerminalPanel::startSsh(const QString &title, const QStringList &args)
{
    m_shell = Ssh;
    m_elevated = false;
    m_title->setText(title);
    QString err;
#ifdef Q_OS_WIN
    QString ssh = QStandardPaths::findExecutable(QStringLiteral("ssh"));
    if (ssh.isEmpty())
        ssh = qEnvironmentVariable("SystemRoot", QStringLiteral("C:\\Windows")) + QStringLiteral("\\System32\\OpenSSH\\ssh.exe");
#else
    const QString ssh = QStringLiteral("ssh");
#endif
    if (!m_term->start(ssh, args, QDir::homePath(), false, &err)) {
        const QByteArray msg = "\x1b[91m" + err.toUtf8() + "\x1b[0m\r\n";
        m_term->writeLocal(msg);
    }
    m_term->setFocus();
}

void TerminalPanel::cdTo(const QString &path)
{
    if (path.isEmpty() || !m_term->isRunning())
        return;
    const QString native = QDir::toNativeSeparators(path);
    QString cmd;
    switch (m_shell) {
    case Cmd: cmd = QStringLiteral("cd /d \"%1\"\r").arg(native); break;
    case PowerShell: cmd = QStringLiteral("Set-Location -LiteralPath '%1'\r").arg(QString(native).replace(u'\'', QStringLiteral("''"))); break;
    case Bash: cmd = QStringLiteral("cd '%1'\r").arg(QString(path).replace(u'\'', QStringLiteral("'\\''"))); break;
    case Ssh: return;
    }
    m_term->sendText(cmd);
    m_term->setFocus();
}
