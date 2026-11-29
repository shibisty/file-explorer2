#pragma once

#include <QAbstractScrollArea>
#include <QStringDecoder>
#include <QVector>
#include <QWidget>

#include <deque>

class PtyProcess;
class QComboBox;
class QLabel;
class QToolButton;

// Эмулятор терминала VT100/xterm: цвета (16/256/truecolor), курсор, области прокрутки,
// альтернативный экран, история, выделение и копирование.
class TerminalWidget : public QAbstractScrollArea
{
    Q_OBJECT
public:
    explicit TerminalWidget(QWidget *parent = nullptr);
    ~TerminalWidget() override;

    bool start(const QString &program, const QStringList &args, const QString &cwd, bool elevated, QString *err);
    bool isRunning() const;
    void sendText(const QString &text);
    void writeLocal(const QByteArray &vt) { feed(vt); } // показать текст (с VT-кодами) в окне
    int columns() const { return m_cols; }
    int rows() const { return m_rows; }

signals:
    void finished(int code);
    void titleChanged(const QString &title);

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void keyPressEvent(QKeyEvent *e) override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void mouseDoubleClickEvent(QMouseEvent *e) override;
    void wheelEvent(QWheelEvent *e) override;
    bool focusNextPrevChild(bool) override { return false; }
    bool event(QEvent *e) override;
    void inputMethodEvent(QInputMethodEvent *e) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery q) const override;
    void scrollContentsBy(int, int) override { viewport()->update(); }

private:
    struct Attr
    {
        QRgb fg = 0, bg = 0;
        bool defFg = true, defBg = true, bold = false, underline = false, inverse = false, italic = false;
        bool operator==(const Attr &o) const
        {
            return fg == o.fg && bg == o.bg && defFg == o.defFg && defBg == o.defBg && bold == o.bold
                   && underline == o.underline && inverse == o.inverse && italic == o.italic;
        }
    };
    struct Cell
    {
        char32_t ch = U' ';
        Attr attr;
    };
    using Line = QVector<Cell>;

    void feed(const QByteArray &data);
    void putChar(char32_t c);
    void control(char32_t c);
    void csi(QChar final, const QString &params);
    void sgr(const QVector<int> &p);
    void lineFeed();
    void scrollUp(int top, int bottom, int n);
    void scrollDown(int top, int bottom, int n);
    void eraseInLine(int mode);
    void eraseInDisplay(int mode);
    void resizeScreen(int cols, int rows);
    void setAltScreen(bool on);
    void reply(const QByteArray &s);
    void updateScrollBar();
    void scheduleUpdate();
    void copySelection();
    void paste();
    QPoint cellAt(const QPoint &pos) const; // x — колонка, y — строка в общей нумерации (история + экран)
    const Line &lineAt(int absRow) const;
    QString selectedText() const;
    QRgb color(const Attr &a, bool fg) const;
    void updateFontMetrics();

    PtyProcess *m_pty = nullptr;
    QStringDecoder m_decoder{QStringDecoder::Utf8};

    int m_cols = 80, m_rows = 24;
    QVector<Line> m_screen;
    QVector<Line> m_savedMain; // основной экран при альтернативном
    std::deque<Line> m_history;
    int m_maxHistory = 5000;
    int m_cx = 0, m_cy = 0;
    int m_savedCx = 0, m_savedCy = 0;
    Attr m_savedAttr;
    bool m_pendingWrap = false;
    int m_top = 0, m_bottom = 23;
    Attr m_attr;
    bool m_cursorVisible = true;
    bool m_appCursor = false;
    bool m_bracketedPaste = false;
    bool m_autoWrap = true;
    bool m_alt = false;
    bool m_origin = false;

    enum State { Ground, Escape, EscIntermediate, Csi, Osc, OscEsc };
    State m_state = Ground;
    QString m_seq;

    // Выделение (в общей нумерации строк)
    QPoint m_selStart{-1, -1}, m_selEnd{-1, -1};
    bool m_selecting = false;

    int m_cw = 8, m_ch = 16, m_ascent = 12;
    bool m_updatePending = false;
    QVector<QRgb> m_palette;
};

// Панель терминала под списком файлов: выбор оболочки, «перейти в папку», закрыть.
class TerminalPanel : public QWidget
{
    Q_OBJECT
public:
    enum Shell { Cmd, PowerShell, Bash, Ssh };
    explicit TerminalPanel(QWidget *parent = nullptr);

    void startShell(Shell shell, bool elevated, const QString &cwd);
    void startSsh(const QString &title, const QStringList &args);
    void cdTo(const QString &path);
    TerminalWidget *terminal() const { return m_term; }
    static QString shellName(Shell s, bool elevated);

signals:
    void closeRequested();
    void syncRequested();

private:
    void restart(Shell shell, bool elevated, const QString &cwd);
    TerminalWidget *m_term = nullptr;
    QLabel *m_title;
    QToolButton *m_menuBtn;
    Shell m_shell = Cmd;
    bool m_elevated = false;
};
