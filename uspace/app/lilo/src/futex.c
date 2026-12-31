#include <errno.h>
#include <stdbool.h>
#include <timeint.h>

#include "futex.h"
#include "exit.h"

int futex_wake_addr(uintptr_t addr, int n) {
    int woken = 0;
    fibril_mutex_lock(&futex_lock);
    list_foreach_safe(waiters, cur, next) {
        if (woken >= n) {
            break;
        }

        futex_waiter_t* w = list_get_instance(cur, futex_waiter_t, waiters_link);
        if (w->addr != addr) {
            continue;
        }

        list_remove(cur);              /* dequeued by the waker: can't be woken twice */
        w->woken = true;
        fibril_condvar_signal(&w->cv);
        woken++;
    }
    fibril_mutex_unlock(&futex_lock);
    return woken;
}

long futex_wait(emu_sigstate_t* st, uint32_t* uaddr, uint32_t val, const struct timespec* rel) {
    if ((uintptr_t) uaddr & 3) {
        return -EINVAL;
    }

    struct timespec deadline;
    if (rel != NULL) {
        if (rel->tv_sec < 0 || rel->tv_nsec < 0 || rel->tv_nsec >= 1000000000L) {
            return -EINVAL;
        }
        getuptime(&deadline);
        deadline.tv_sec += rel->tv_sec;
        deadline.tv_nsec += rel->tv_nsec;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000L;
        }
    }

    futex_waiter_t w = { .addr = (uintptr_t) uaddr };
    link_initialize(&w.waiters_link);
    fibril_condvar_initialize(&w.cv);
    long ret = 0;

    fibril_mutex_lock(&futex_lock);

    /* The check and the enqueue are atomic w.r.t. wakers, who also take futex_lock. */
    if (__atomic_load_n(uaddr, __ATOMIC_SEQ_CST) != val) {
        fibril_mutex_unlock(&futex_lock);
        return -EAGAIN;
    }
    list_append(&w.waiters_link, &waiters);

    while (!w.woken) {
        if (emu_rc() != EMU_CONTINUE || signal_interrupts(st)) {
            ret = -EINTR;
            break;
        }
        if (rel == NULL) {
            fibril_condvar_wait(&w.cv, &futex_lock);
        } else {
            struct timespec now;
            getuptime(&now);
            nsec_t left = ts_sub_diff(&deadline, &now);
            if (left <= 0) {
                ret = -ETIMEDOUT;
                break;
            }
            fibril_condvar_wait_timeout(&w.cv, &futex_lock, NSEC2USEC((left + 999)));
        }
    }
    if (!w.woken) {
        list_remove(&w.waiters_link);    /* left by timeout or signal */
    }
    fibril_mutex_unlock(&futex_lock);
    return w.woken ? 0 : ret;              /* a real wake wins over a simultaneous signal */
}

void futex_kick_all(void) {
    fibril_mutex_lock(&futex_lock);
    list_foreach(waiters, waiters_link, futex_waiter_t, w) {
        fibril_condvar_signal(&w->cv);
    }
    fibril_mutex_unlock(&futex_lock);
}
