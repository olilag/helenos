#ifndef LILO_FUTEX_H
#define LILO_FUTEX_H

#include <adt/list.h>
#include <fibril_synch.h>
#include <stdbool.h>
#include <stdint.h>

#include "signal.h"

typedef struct {
    link_t waiters_link;
    uintptr_t addr;            /* the key */
    fibril_condvar_t cv;
    bool woken;                /* set by the waker, under futex_lock */
} futex_waiter_t;

static FIBRIL_MUTEX_INITIALIZE(futex_lock);
static LIST_INITIALIZE(waiters);   /* one list is fine to start; hash by addr later */

int futex_wake_addr(uintptr_t addr, int n);
long futex_wait(emu_sigstate_t* st, uint32_t* uaddr, uint32_t val, const struct timespec* rel);
void futex_kick_all(void);

#endif
