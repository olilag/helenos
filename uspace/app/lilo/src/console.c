#include <abi/arch/masq.h>
#include <fibril.h>
#include <io/console.h>
#include <mem.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <str.h>

#include "console.h"
#include "emu_process.h"
#include "emu_thread.h"
#include "exit.h"
#include "signal.h"
#include "tty.h"

static console_ctrl_t* m_console;
static FILE* m_ofile;

/* Longest output is e.g. "\x1b[15;8~" (8 bytes); 16 leaves room. */
#define KBD_BYTES_MAX 16

typedef struct {
    keycode_t key;
    char final;   /* final byte of the sequence */
    int num;      /* parameter for "ESC [ num ~" keys, 0 otherwise */
    bool ss3;     /* unmodified form is "ESC O x" instead of "ESC [ x" */
} special_key_t;

static const special_key_t special_keys[] = {
    { KC_UP, 'A', 0, false },
    { KC_DOWN, 'B', 0, false },
    { KC_RIGHT, 'C', 0, false },
    { KC_LEFT, 'D', 0, false },
    { KC_HOME, 'H', 0, false },
    { KC_END, 'F', 0, false },
    { KC_INSERT, '~', 2, false },
    { KC_DELETE, '~', 3, false },
    { KC_PAGE_UP, '~', 5, false },
    { KC_PAGE_DOWN, '~', 6, false },
    { KC_F1, 'P', 0, true  },
    { KC_F2, 'Q', 0, true  },
    { KC_F3, 'R', 0, true  },
    { KC_F4, 'S', 0, true  },
    { KC_F5, '~', 15, false },
    { KC_F6, '~', 17, false },
    { KC_F7, '~', 18, false },
    { KC_F8, '~', 19, false },
    { KC_F9, '~', 20, false },
    { KC_F10, '~', 21, false },
    { KC_F11, '~', 23, false },
    { KC_F12, '~', 24, false },
};

/* xterm modifier parameter: 1 + Shift(1) + Alt(2) + Ctrl(4). */
static int xterm_mod_param(keymod_t mods) {
    int m = 1;
    if (mods & KM_SHIFT) {
        m += 1;
    }
    if (mods & KM_ALT) {
        m += 2;
    }
    if (mods & KM_CTRL) {
        m += 4;
    }
    return m;
}

static size_t encode_special(const special_key_t* sk, keymod_t mods, char* buf, size_t size) {
    int m = xterm_mod_param(mods);
    int len;

    if (sk->final == '~') {
        if (m == 1) {
            len = snprintf(buf, size, "\x1b[%d~", sk->num);
        } else {
            len = snprintf(buf, size, "\x1b[%d;%d~", sk->num, m);
        }
    } else {
        if (m == 1) {
            len = snprintf(buf, size, sk->ss3 ? "\x1bO%c" : "\x1b[%c", sk->final);
        } else {
            len = snprintf(buf, size, "\x1b[1;%d%c", m, sk->final);
        }
    }

    if (len < 0 || (size_t) len >= size) {
        return 0;
    }

    return (size_t) len;
}

static char32_t ctrl_fold(char32_t c) {
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 1;      /* Ctrl+c -> 0x03 */
    }
    if (c >= '@' && c <= '_') {
        return c - '@';          /* A-Z, [ \ ] ^ _ and @ -> 0x00..0x1F */
    }
    if (c == ' ') {
        return 0x00;
    }
    if (c == '?') {
        return 0x7F;
    }
    return c;
}

/*
 * Translate one keyboard event into the bytes a terminal would send.
 * Returns the number of bytes written to buf (0 if none).
 */
static size_t kbd_event_to_bytes(const kbd_event_t* ev, char* buf, size_t size) {
    if (ev->type != KEY_PRESS) {
        return 0;
    }

    for (size_t i = 0; i < sizeof(special_keys) / sizeof(special_keys[0]); i++) {
        if (special_keys[i].key == ev->key) {
            return encode_special(&special_keys[i], ev->mods, buf, size);
        }
    }

    char32_t c;
    switch (ev->key) {
    case KC_ENTER:
    case KC_NENTER:
        c = '\r';
        break;
    case KC_BACKSPACE:
        c = 0x7F;
        break;
    case KC_TAB:
        c = '\t';
        break;
    case KC_ESCAPE:
        c = 0x1B;
        break;
    default:
        c = ev->c;
        break;
    }

    if (c == '\0') {
        return 0;
    }

    if (ev->mods & KM_CTRL) {
        c = ctrl_fold(c);
    }

    size_t off = 0;
    if ((ev->mods & KM_ALT) && off < size) {
        buf[off++] = 0x1B;
    }

    if (chr_encode(c, buf, &off, size) != EOK) {
        return 0;
    }

    return off;
}

static void handle_key(tty_t* tty, const kbd_event_t* kev) {
    if (kev->type != KEY_PRESS) {
        return;
    }

    char bytes[KBD_BYTES_MAX];
    size_t n = kbd_event_to_bytes(kev, bytes, sizeof(bytes));
    if (n > 0) {
        tty_receive(tty, bytes, n);
    }
}

static void c_get_size(unsigned short* cols, unsigned short* rows) {
    sysarg_t cs, rs;
    if (console_get_size(m_console, &cs, &rs) != EOK) {
        cs = 80;
        rs = 24;
    }

    *cols = cs;
    *rows = rs;
}

static void handle_resize(tty_t* tty) {
    // query new size and call tty callback
    unsigned short cols, rows;
    c_get_size(&cols, &rows);
    tty_set_size(tty, cols, rows);
}

static errno_t console_reader(void* arg) {
    tty_t* tty = arg;

    int rc;
    while ((rc = emu_rc()) == -1) {
        cons_event_t cev;

        if (console_get_event(m_console, &cev) != EOK) {
            continue;
        }

        switch (cev.type) {
        case CEV_KEY:
            handle_key(tty, &cev.ev.key);
            break;
        case CEV_RESIZE:
            handle_resize(tty);
            break;
        default:
            continue;
        }
    }

    console_done(m_console);

    return EOK;
}

errno_t console_reader_init(console_ctrl_t* console, FILE* ofile, tty_t* tty) {
    m_console = console;
    m_ofile = ofile;

    unsigned short cols, rows;
    c_get_size(&cols, &rows);
    tty_set_size(tty, cols, rows);

    fid_t reader = fibril_create(console_reader, tty);
    if (reader == NULL) {
        return ENOMEM;
    }

    fibril_start(reader);

    return EOK;
}

static void term_byte(console_ctrl_t* con, FILE* ofile, unsigned char c);

static void tty_output(void* arg, const char* chars, size_t size) {
    for (size_t i = 0; i < size; i++) {
        term_byte(m_console, m_ofile, chars[i]);
    }
}

static void tty_flush(void* arg) {
    console_flush(m_console);
}

static void tty_signal(void* arg, int sig) {
    emu_process_t* proc = emu_process_active();
    raise_signal_process(proc, sig);
}

static bool tty_interrupted(void* arg, masq_t* ctx) {
    return signal_interrupts(&thread_of(ctx)->sig);
}

tty_ops_t tty_ops = {
    .output = tty_output,
    .flush = tty_flush,
    .signal = tty_signal,
    .interrupted = tty_interrupted,
};

static void term_byte(console_ctrl_t* con, FILE* ofile, unsigned char c) {
    if (c == '\r' || c == '\b') {
        sysarg_t x, y;
        console_flush(con);
        console_get_pos(con, &x, &y);
        if (c == '\r') {
            console_set_pos(con, 0, y);
        } else if (x > 0) {
            console_set_pos(con, x - 1, y);
        }
    } else if ((c >= 0x20 && c != 0x7F) || c == '\n' || c == '\t') {
        fputc(c, ofile);
    }
}
