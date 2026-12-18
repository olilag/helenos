#include <abi/arch/masq.h>
#include <errno.h>
#include <fbfont/font-8x16.h>
#include <macros.h>
#include <stdbool.h>
#include <time.h>
#include <timeint.h>

#include "asm/signal.h"
#include "consts.h"
#include "tty.h"

static void ready_push(tty_t* tty, const char* buf, size_t n) {
    for (size_t i = 0; i < n; i++) {
        size_t pos = (tty->ready_head + tty->ready_count) % TTY_READY_MAX;
        tty->ready[pos] = buf[i];
        tty->ready_count++;
    }
}

static void ready_pop(tty_t* tty, char* buf, size_t n) {
    for (size_t i = 0; i < n; i++) {
        buf[i] = tty->ready[tty->ready_head];
        tty->ready_head = (tty->ready_head + 1) % TTY_READY_MAX;
        tty->ready_count--;
    }
}

static void flush_input(tty_t* tty) {
    tty->line_len = 0;
    tty->ready_head = 0;
    tty->ready_count = 0;
    tty->lines_head = 0;
    tty->lines_count = 0;
}

static void out_raw(tty_t* tty, const char* buf, size_t n) {
    if (n > 0) {
        tty->ops->output(tty->arg, buf, n);
    }
}

static void out_processed(tty_t* tty, const char* buf, size_t n) {
    tcflag_t of = tty->termios.c_oflag;

    if (!(of & OPOST) || !(of & ONLCR)) {
        out_raw(tty, buf, n);
        return;
    }

    size_t start = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == '\n') {
            out_raw(tty, buf + start, i - start);
            out_raw(tty, "\r\n", 2);
            start = i + 1;
        }
    }
    out_raw(tty, buf + start, n - start);
}

static bool echoes_as_caret(tty_t* tty, uint8_t c) {
    return (tty->termios.c_lflag & ECHOCTL) && ((c < 0x20 && c != '\t' && c != '\n') || c == 0x7F);
}

static void echo_byte(tty_t* tty, uint8_t c) {
    if (!(tty->termios.c_lflag & ECHO)) {
        return;
    }

    if (echoes_as_caret(tty, c)) {
        char s[2] = { '^', c == 0x7F ? '?' : (char) (c + '@') };
        out_raw(tty, s, 2);
    } else {
        char ch = (char) c;
        out_processed(tty, &ch, 1);
    }
}

static bool is_cc(tty_t* tty, int idx, uint8_t c) {
    cc_t v = tty->termios.c_cc[idx];
    return v != TTY_VDISABLE && v == c;
}

/* Remove last character (based on IUTF8) of the line, visually if ECHOE. */
static bool erase_char(tty_t* tty) {
    if (tty->line_len == 0) {
        return false;
    }

    size_t end = tty->line_len;
    size_t start = end - 1;
    if (tty->termios.c_iflag & IUTF8) {
        while (start > 0 && ((uint8_t) tty->line[start] & 0xC0) == 0x80) {
            start--;
        }
    }
    tty->line_len = start;

    tcflag_t lf = tty->termios.c_lflag;
    if ((lf & ECHO) && (lf & ECHOE)) {
        size_t cols = 1;
        if (end - start == 1 && echoes_as_caret(tty, (uint8_t) tty->line[start])) {
            cols = 2;
        }
        for (size_t i = 0; i < cols; i++) {
            out_raw(tty, "\b \b", 3);
        }
    }
    return true;
}

static bool is_blank(char c) {
    return c == ' ' || c == '\t';
}

static void erase_word(tty_t* tty) {
    while (tty->line_len > 0 && is_blank(tty->line[tty->line_len - 1])) {
        erase_char(tty);
    }
    while (tty->line_len > 0 && !is_blank(tty->line[tty->line_len - 1])) {
        erase_char(tty);
    }
}

static void commit_line(tty_t* tty) {
    size_t n = tty->line_len;
    tty->line_len = 0;

    if (n > TTY_READY_MAX - tty->ready_count || tty->lines_count == TTY_LINES_MAX) {
        out_raw(tty, "\a", 1);  /* no room; drop the line */
        return;
    }

    ready_push(tty, tty->line, n);
    size_t slot = (tty->lines_head + tty->lines_count) % TTY_LINES_MAX;
    tty->line_lens[slot] = n;
    tty->lines_count++;
    fibril_condvar_broadcast(&tty->readable);
}

static void tty_raise(tty_t* tty, int sig) {
    if (tty->ops->signal != NULL) {
        tty->ops->signal(tty->arg, sig);
        fibril_condvar_broadcast(&tty->readable);
    }
}

static void input_byte(tty_t* tty, uint8_t c) {
    struct termios *t = &tty->termios;
    tcflag_t lf = t->c_lflag;

    /* Input translation */
    if (c == '\r') {
        if (t->c_iflag & IGNCR) {
            return;
        }
        if (t->c_iflag & ICRNL) {
            c = '\n';
        }
    } else if (c == '\n' && (t->c_iflag & INLCR)) {
        c = '\r';
    }

    /* Signal characters */
    if (lf & ISIG) {
        int sig;
        bool hit = true;

        if (is_cc(tty, VINTR, c)) {
            sig = SIGINT;
        } else if (is_cc(tty, VQUIT, c)) {
            sig = SIGQUIT;
        } else if (is_cc(tty, VSUSP, c)) {
            sig = SIGTSTP;
        } else {
            hit = false;
        }

        if (hit) {
            if (!(lf & NOFLSH)) {
                flush_input(tty);
            }
            echo_byte(tty, c);
            tty_raise(tty, sig);
            return;
        }
    }

    /* Non-canonical: every byte is immediately readable */
    if (!(lf & ICANON)) {
        if (tty->ready_count < TTY_READY_MAX) {
            char ch = (char) c;
            ready_push(tty, &ch, 1);
            fibril_condvar_broadcast(&tty->readable);
        }
        echo_byte(tty, c);
        return;
    }

    /* Canonical: line editing */
    if (is_cc(tty, VERASE, c)) {
        if (erase_char(tty) && !(lf & ECHOE)) {
            echo_byte(tty, c);
        }
        return;
    }

    if ((lf & IEXTEN) && is_cc(tty, VWERASE, c)) {
        erase_word(tty);
        return;
    }

    if (is_cc(tty, VKILL, c)) {
        if ((lf & ECHOK) && (lf & ECHOKE) && (lf & ECHOE)) {
            while (erase_char(tty)) { }
        } else {
            tty->line_len = 0;
            echo_byte(tty, c);
            if ((lf & ECHO) && (lf & ECHOK)) {
                out_processed(tty, "\n", 1);
            }
        }
        return;
    }

    if (is_cc(tty, VEOF, c)) {
        commit_line(tty);  /* EOF char itself is not stored or echoed */
        return;
    }

    if (c == '\n' || is_cc(tty, VEOL, c)) {
        /* Room for the terminator is always reserved below. */
        tty->line[tty->line_len++] = (char) c;
        if (lf & ECHO) {
            echo_byte(tty, c);
        } else if ((lf & ECHONL) && c == '\n') {
            out_processed(tty, "\n", 1);
        }
        commit_line(tty);
        return;
    }

    if (tty->line_len < TTY_LINE_MAX - 1) {
        tty->line[tty->line_len++] = (char) c;
        echo_byte(tty, c);
    } else {
        out_raw(tty, "\a", 1);
    }
}

void tty_init(tty_t* tty, const tty_ops_t* ops, void* arg) {
    fibril_mutex_initialize(&tty->lock);
    fibril_condvar_initialize(&tty->readable);
    tty->ops = ops;
    tty->arg = arg;
    flush_input(tty);

    struct termios* t = &tty->termios;
    t->c_iflag = ICRNL | IUTF8;
    t->c_oflag = OPOST | ONLCR;
    t->c_cflag = B38400 | CS8 | CREAD;
    t->c_lflag = ISIG | ICANON | ECHO | ECHOE | ECHOK | ECHOKE | ECHOCTL | IEXTEN;
    t->c_line = N_TTY;

    for (int i = 0; i < NCCS; i++) {
        t->c_cc[i] = TTY_VDISABLE;
    }
    t->c_cc[VINTR] = 0x03;    /* ^C */
    t->c_cc[VQUIT] = 0x1C;    /* ^\ */
    t->c_cc[VERASE] = 0x7F;   /* DEL */
    t->c_cc[VKILL] = 0x15;    /* ^U */
    t->c_cc[VEOF] = 0x04;     /* ^D */
    t->c_cc[VWERASE] = 0x17;  /* ^W */
    t->c_cc[VSUSP] = 0x1A;    /* ^Z */
    t->c_cc[VMIN] = 1;
    t->c_cc[VTIME] = 0;

	tty->winsize.ws_col = 80;
    tty->winsize.ws_row = 24;
	tty->winsize.ws_xpixel = 80 * FONT_WIDTH;
	tty->winsize.ws_ypixel = 24 * FONT_WIDTH;
}

static void out_flush(tty_t* tty) {
    if (tty->ops->flush != NULL) {
        tty->ops->flush(tty->arg);
    }
}

void tty_receive(tty_t* tty, const char* buf, size_t size) {
    fibril_mutex_lock(&tty->lock);
    for (size_t i = 0; i < size; i++) {
        input_byte(tty, (uint8_t) buf[i]);
    }
    out_flush(tty);
    fibril_mutex_unlock(&tty->lock);
}

static usec_t now_usec(void) {
    struct timespec now;
    getuptime(&now);
    return SEC2USEC(now.tv_sec) + NSEC2USEC(now.tv_nsec);
}

#define VTIME_UNIT_USEC 100000  /* VTIME is in deciseconds */

static long tty_wait_input(tty_t* tty, size_t size, masq_t* ctx) {
    bool timer_on = false;
    usec_t deadline = 0;
    size_t seen = 0;

    while (true) {
        bool timed = false;

        if (tty->termios.c_lflag & ICANON) {
            if (tty->lines_count > 0) {
                return 0;
            }
        } else {
            size_t vmin = tty->termios.c_cc[VMIN];
            usec_t vtime = (usec_t) tty->termios.c_cc[VTIME] * VTIME_UNIT_USEC;
            size_t avail = tty->ready_count;

            if (size == 0) {
                return 0;
            }

            if (vmin > 0) {
                size_t need = min(vmin, size);
                if (avail >= need) {
                    return 0;
                }
                if (vtime > 0 && avail > 0) {
                    /* Inter-byte timer: restart whenever new bytes arrived. */
                    if (!timer_on || avail != seen) {
                        deadline = now_usec() + vtime;
                        seen = avail;
                        timer_on = true;
                    }
                    timed = true;
                }
            } else {
                if (avail > 0 || vtime == 0) {
                    return 0;            /* data ready, or pure poll */
                }
                if (!timer_on) {
                    deadline = now_usec() + vtime;
                    timer_on = true;
                }
                timed = true;
            }
        }

        if (tty->ops->interrupted != NULL && tty->ops->interrupted(tty->arg, ctx)) {
            return -EINTR;
        }

        if (timed) {
            usec_t now = now_usec();
            if (now >= deadline) {
                return 0;                /* timeout: caller returns what exists */
            }
            fibril_condvar_wait_timeout(&tty->readable, &tty->lock, deadline - now);
        } else {
            fibril_condvar_wait(&tty->readable, &tty->lock);
        }
    }
}

ssize_t tty_read(tty_t* tty, void* buf, size_t size, masq_t* ctx) {
    size_t n;

    fibril_mutex_lock(&tty->lock);

    long err = tty_wait_input(tty, size, ctx);
    if (err != 0) {
        fibril_mutex_unlock(&tty->lock);
        return err;
    }

    if (tty->termios.c_lflag & ICANON) {
        size_t *len = &tty->line_lens[tty->lines_head];
        n = min(*len, size);
        ready_pop(tty, buf, n);

        if (n == *len) {
            /* Whole line consumed (or zero-length line = EOF). */
            tty->lines_head = (tty->lines_head + 1) % TTY_LINES_MAX;
            tty->lines_count--;
        } else {
            *len -= n;
        }
    } else {
        n = min(tty->ready_count, size);
        ready_pop(tty, buf, n);
    }

    fibril_mutex_unlock(&tty->lock);
    return n;
}

ssize_t tty_write(tty_t* tty, const void* buf, size_t size) {
    fibril_mutex_lock(&tty->lock);
    out_processed(tty, buf, size);
    out_flush(tty);
    fibril_mutex_unlock(&tty->lock);
    return size;
}

static void tty_get_termios(tty_t* tty, struct termios* t) {
    fibril_mutex_lock(&tty->lock);
    *t = tty->termios;
    fibril_mutex_unlock(&tty->lock);
}

static void tty_set_termios(tty_t* tty, const struct termios* t, bool flush) {
    fibril_mutex_lock(&tty->lock);

    if (flush) {
        flush_input(tty);
    }

    bool was_canon = tty->termios.c_lflag & ICANON;
    bool now_canon = t->c_lflag & ICANON;

    if (was_canon && !now_canon) {
        /* Partially edited line becomes raw input. */
        if (tty->line_len <= TTY_READY_MAX - tty->ready_count) {
            ready_push(tty, tty->line, tty->line_len);
        }
        tty->line_len = 0;
        tty->lines_head = 0;
        tty->lines_count = 0;
    } else if (!was_canon && now_canon && tty->ready_count > 0) {
        /* Leftover raw bytes are treated as one complete line. */
        tty->lines_head = 0;
        tty->line_lens[0] = tty->ready_count;
        tty->lines_count = 1;
    }

    tty->termios = *t;
    fibril_condvar_broadcast(&tty->readable);
    fibril_mutex_unlock(&tty->lock);
}

static void tty_get_winsize(tty_t* tty, struct winsize* ws) {
	fibril_mutex_lock(&tty->lock);
	*ws = tty->winsize;
	fibril_mutex_unlock(&tty->lock);
}

static void tty_set_winsize(tty_t* tty, const struct winsize* ws) {
	fibril_mutex_lock(&tty->lock);

	bool changed = tty->winsize.ws_row != ws->ws_row ||
	    tty->winsize.ws_col != ws->ws_col ||
	    tty->winsize.ws_xpixel != ws->ws_xpixel ||
	    tty->winsize.ws_ypixel != ws->ws_ypixel;

	tty->winsize = *ws;

	if (changed) {
	    tty_raise(tty, SIGWINCH);
	}

	fibril_mutex_unlock(&tty->lock);
}

void tty_set_size(tty_t* tty, unsigned short cols, unsigned short rows) {
    struct winsize ws = {
        .ws_col = cols,
        .ws_row = rows,
        .ws_xpixel = cols * FONT_WIDTH,
        .ws_ypixel = rows * FONT_WIDTH,
    };

    tty_set_winsize(tty, &ws);
}

long tty_ioctl(tty_t* tty, unsigned long request, void* argp) {
    long ret;

    switch (request) {
    case TCGETS:
        tty_get_termios(tty, argp);
        ret = EOK;
        break;
    case TCSETS:
    case TCSETSW:
        tty_set_termios(tty, argp, false);
        ret = EOK;
        break;
    case TCSETSF:
        tty_set_termios(tty, argp, true);
        ret = EOK;
        break;
    case TIOCGWINSZ:
        tty_get_winsize(tty, argp);
        ret = EOK;
        break;
    case TIOCSWINSZ:
        tty_set_winsize(tty, argp);
        ret = EOK;
        break;
    case TCXONC: {
        int action = (int) (uintptr_t) argp;
        ret = (action >= TCOOFF && action <= TCION) ? EOK : -EINVAL;
        break;
    }
    default:
        ret = -ENOTTY;
        break;
    }

    return ret;
}

void tty_interrupt(tty_t* tty) {
    fibril_mutex_lock(&tty->lock);
    fibril_condvar_broadcast(&tty->readable);
    fibril_mutex_unlock(&tty->lock);
}

static bool tty_poll_ready_locked(tty_t* tty) {
    if (tty->termios.c_lflag & ICANON) {
        return tty->lines_count > 0;
    }
    size_t vmin = tty->termios.c_cc[VMIN];
    size_t vtime = tty->termios.c_cc[VTIME];
    size_t amt = (vmin > 0 && vtime == 0) ? vmin : 1;
    return tty->ready_count >= amt;
}

long tty_wait_readable(tty_t* tty, int64_t timeout_usec, masq_t* ctx) {
    usec_t deadline = (timeout_usec >= 0) ? now_usec() + timeout_usec : 0;
    long ret = 0;

    fibril_mutex_lock(&tty->lock);
    while (!tty_poll_ready_locked(tty)) {
        if (tty->ops->interrupted != NULL && tty->ops->interrupted(tty->arg, ctx)) {
            ret = -EINTR;
            break;
        }
        if (timeout_usec < 0) {
            fibril_condvar_wait(&tty->readable, &tty->lock);
        } else {
            usec_t now = now_usec();
            if (now >= deadline) {
                ret = -ETIMEOUT;
                break;
            }
            fibril_condvar_wait_timeout(&tty->readable, &tty->lock, deadline - now);
        }
    }
    fibril_mutex_unlock(&tty->lock);
    return ret;
}

bool tty_poll_readable(tty_t* tty) {
    fibril_mutex_lock(&tty->lock);
    bool ready = tty_poll_ready_locked(tty);
    fibril_mutex_unlock(&tty->lock);
    return ready;
}
