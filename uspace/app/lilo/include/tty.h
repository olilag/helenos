#ifndef LILO_TTY_H
#define LILO_TTY_H

#include <abi/arch/masq.h>
#include <fibril_synch.h>
#include <stddef.h>
#include <stdint.h>
#include <types/common.h>

#include "asm/termios.h"

#define TTY_VDISABLE 0

typedef struct {
    /* Send bytes to the display. Called with the tty lock held. */
    void (*output)(void* arg, const char* buf, size_t size);
    /* Deliver a signal to the foreground job. May be NULL. */
    void (*signal)(void* arg, int sig);
    /* Flush output. May be NULL. */
    void (*flush)(void* arg);
    /* Should a blocked call return EINTR? */
    bool (*interrupted)(void* arg, masq_t* ctx);
} tty_ops_t;

#define TTY_LINE_MAX  4096
#define TTY_READY_MAX 8192
#define TTY_LINES_MAX 64

typedef struct {
    fibril_mutex_t lock;
    fibril_condvar_t readable;
    struct termios termios;
    struct winsize winsize;
    const tty_ops_t* ops;
    void* arg;

    /* Line being edited (canonical mode). */
    char line[TTY_LINE_MAX];
    size_t line_len;

    /* Bytes available to read(). */
    char ready[TTY_READY_MAX];
    size_t ready_head;
    size_t ready_count;

    /* Lengths of committed lines in ready (canonical mode). */
    size_t line_lens[TTY_LINES_MAX];
    size_t lines_head;
    size_t lines_count;
} tty_t;

void tty_init(tty_t* tty, const tty_ops_t* ops, void* arg);
void tty_receive(tty_t* tty, const char* buf, size_t size);
void tty_set_size(tty_t* tty, unsigned short cols, unsigned short rows);
void tty_interrupt(tty_t* tty);
long tty_wait_readable(tty_t* tty, int64_t timeout_usec, masq_t* ctx);
bool tty_poll_readable(tty_t* tty);
void tty_wake_all(void);

ssize_t tty_read(tty_t* tty, void* buf, size_t size, masq_t* ctx);
ssize_t tty_write(tty_t* tty, const void* buf, size_t size);
long tty_ioctl(tty_t* tty, unsigned long request, void* argp);

#endif
