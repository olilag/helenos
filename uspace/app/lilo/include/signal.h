#ifndef LILO_SIGNAL_H
#define LILO_SIGNAL_H

#include <abi/arch/masq.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <time.h>

#include "asm/signal.h"

typedef struct emu_process emu_process_t;
typedef struct emu_thread emu_thread_t;

typedef struct {
    void (*sa_handler)(int);
    sigset_t sa_mask;
    unsigned int sa_flags;
    void (*sa_restorer)(void);
} emu_sigaction_t;

typedef struct {
    sigset_t mask;                  /* accessed only by owning thread */
    atomic_uint_fast64_t pending;   /* thread-directed (tgkill) */
    sigset_t saved_mask;            /* temp mask, owner only */
    bool restore_saved_mask;        /* accessed only by owning thread */
} emu_sigstate_t;

long sigaction(int sig, const struct sigaction* act, struct sigaction* oldact);
long sigprocmask(emu_sigstate_t* st, int how, const sigset_t* set, sigset_t* oldset);
void sigreturn(masq_t *ctx);

long signal_raise_process(emu_process_t* proc, int sig, bool interrupt_tty);
long signal_raise_thread(emu_sigstate_t* st, int sig);

void signal_handle_pending(masq_t* ctx);
bool signal_interrupts(emu_sigstate_t* st);
long signal_sleep(emu_sigstate_t* st, const struct timespec* deadline);
void signal_set_temp_mask(emu_sigstate_t* st, sigset_t mask);
void signal_restore_mask(emu_sigstate_t* st);
void signal_thread_init(emu_sigstate_t* child, emu_sigstate_t* parent);

#endif
