#include <abi/arch/masq.h>
#include <time.h>

#include "emu_thread.h"
#include "files.h"
#include "signal.h"
#include "syscalls.h"

struct timeval {
    time_t tv_sec;
    long tv_usec;
};

struct pselect_sig {
    sigset_t* sigset;
    size_t sigsetsize;
};

#define TIMEOUT_FOREVER (-1)

/* Converts to microseconds, rounding up so we never wake early. */
static int64_t timeout_to_usec(int64_t sec, int64_t nsec) {
    if (sec < 0 || nsec < 0 || nsec >= 1000000000L) {
        return -EINVAL;
    }
    if (sec > INT64_MAX / 1000000 - 1) {
        return TIMEOUT_FOREVER;  /* effectively infinite */
    }
    return sec * 1000000 + (nsec + 999) / 1000;
}

static long do_select(int nfds, unsigned long* readfds, unsigned long* writefds,
    unsigned long* exceptfds, int64_t timeout_usec, const sigset_t* tmp_mask, masq_t* masq) {
    long ret;

    if (nfds < 0) {
        return -EINVAL;
    }
    if (nfds > 1 || writefds != NULL) {
        return -ENOSYS;
    }

    tty_t* tty = NULL;
    if (nfds == 1) {
        if (readfds == NULL || !(readfds[0] & 1)) {
            return -ENOSYS;
        }
        openedfile_t* file = openedfile_get_by_fd(0);
        if (file == NULL || file->type != FILE_TYPE_TTY) {
            return -EBADF;
        }
        tty = file->tty;
    }

    /* Only after validation, so error paths don't leak the temporary mask. */
    if (tmp_mask != NULL) {
        signal_set_temp_mask(&thread_of(masq)->sig, *tmp_mask);
    }

    if (tty == NULL) {
        /* select(0, ...) is a sleep */
        if (timeout_usec < 0) {
            ret = signal_sleep(&thread_of(masq)->sig, NULL);
        } else {
            struct timespec end;
            getuptime(&end);
            ts_add_diff(&end, timeout_usec * 1000);
            ret = signal_sleep(&thread_of(masq)->sig, &end);
        }
    } else {
        errno_t w = tty_wait_readable(tty, timeout_usec, masq);
        if (w == 0) {
            ret = 1;
        } else if (w == ETIMEOUT) {
            readfds[0] &= ~1UL;
            ret = 0;
        } else {
            ret = -w;  /* EINTR */
        }
        if (ret >= 0 && exceptfds != NULL) {
            exceptfds[0] &= ~1UL;
        }
    }

    // mask is restored in signal_handle_pending() in thread loop
    return ret;
}

DEFINE_LINUX_SYSCALL5(select, int, nfds, unsigned long*, readfds, unsigned long*, writefds,
    unsigned long*, exceptfds, struct timeval*, timeout) {
    long ret;
    int64_t usec = TIMEOUT_FOREVER;
    struct timespec start;

    if (timeout != NULL) {
        usec = timeout_to_usec(timeout->tv_sec, (int64_t) timeout->tv_usec * 1000);
        if (usec == -EINVAL) {
            ret = -EINVAL;
            goto finish;
        }
        getuptime(&start);
    }

    ret = do_select(nfds, readfds, writefds, exceptfds, usec, NULL, masq);

    if (timeout != NULL) {
        /* Linux writes the remaining time back */
        struct timespec now, end = start;
        getuptime(&now);
        ts_add_diff(&end, usec * 1000);
        nsec_t left = ts_sub_diff(&end, &now);
        if (left < 0) {
            left = 0;
        }
        timeout->tv_sec = left / 1000000000L;
        timeout->tv_usec = (left % 1000000000L) / 1000;
    }

finish:
    LOG_SYSCALL(ret, "%d, %p, %p, %p, %p", nfds, readfds, writefds, exceptfds, timeout);
    return ret;
}

DEFINE_LINUX_SYSCALL6(pselect6, int, nfds, unsigned long*, readfds, unsigned long*, writefds,
    unsigned long*, exceptfds, struct timespec*, timeout, const struct pselect_sig*, sig) {
    long ret;
    int64_t usec = TIMEOUT_FOREVER;
    const sigset_t* mask = NULL;

    if (timeout != NULL) {
        usec = timeout_to_usec(timeout->tv_sec, timeout->tv_nsec);
        if (usec == -EINVAL) {
            ret = -EINVAL;
            goto finish;
        }
    }
    if (sig != NULL && sig->sigset != NULL) {
        if (sig->sigsetsize != 8) {
            ret = -EINVAL;
            goto finish;
        }
        mask = sig->sigset;
    }

    /* pselect6 does not modify the timeout. */
    ret = do_select(nfds, readfds, writefds, exceptfds, usec, mask, masq);

finish:
    LOG_SYSCALL(ret, "%d, %p, %p, %p, %p, %p", nfds, readfds, writefds, exceptfds, timeout, sig);
    return ret;
}
