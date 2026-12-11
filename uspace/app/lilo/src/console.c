#include <fibril.h>
#include <io/console.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <str.h>

#include "console.h"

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

static void handle_key(const kbd_event_t* kev) {
    if (kev->type != KEY_PRESS) {
        return;
    }

    char bytes[KBD_BYTES_MAX];
    size_t n = kbd_event_to_bytes(kev, bytes, sizeof(bytes));
    if (n > 0) {
        for (size_t i = 0; i < n; i++) {
            printf("0x%02x ", bytes[i]);
        }
        printf("\n");
    }
}

static void handle_resize(void) {
    // query new size and call tty callback
}

static errno_t console_reader(void* arg) {
    while (true) {
        cons_event_t cev;

        if (console_get_event(m_console, &cev) != EOK) {
            continue;
        }

        switch (cev.type) {
        case CEV_KEY:
            handle_key(&cev.ev.key);
            break;
        case CEV_POS:
            handle_resize();
            break;
        default:
            continue;;
        }
    }

    return EOK;
}

errno_t console_reader_init(console_ctrl_t* console, FILE* ofile) {
    m_console = console;
    m_ofile = ofile;

    fid_t reader = fibril_create(console_reader, NULL);
    if (reader == NULL) {
        return ENOMEM;
    }

    fibril_start(reader);

    return EOK;
}

void c_get_size(unsigned short* cols, unsigned short* rows) {
    sysarg_t cs, rs;
    if (console_get_size(m_console, &cs, &rs) != EOK) {
        cs = 0;
        rs = 0;
    }

    *cols = cs;
    *rows = rs;
}

void c_get_pos(unsigned short* x, unsigned short* y) {
    sysarg_t col, row;
    if (console_get_pos(m_console, &col, &row) != EOK) {
        col = 0;
        row = 0;
    }

    *x = col;
    *y = row;
}

void c_set_pos(unsigned short x, unsigned short y) {
    console_set_pos(m_console, x, y);
}

void c_put(unsigned short x, unsigned short y, char32_t c) {
    c_set_pos(x, y);
    fputuc(c, m_ofile);
    console_flush(m_console);
}

void c_clear(unsigned short x, unsigned short y, unsigned short n) {
    c_set_pos(x, y);

    for (unsigned short i = 0; i < n; i++) {
        fputuc(' ', m_ofile);
    }

    console_flush(m_console);
}

void c_scroll_up(void) {
    fputuc('\n', m_ofile);
    console_flush(m_console);
}
