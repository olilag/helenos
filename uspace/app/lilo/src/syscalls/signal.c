#include <stddef.h>

#include "asm/signal.h"
#include "signal.h"
#include "syscalls.h"

DEFINE_LINUX_SYSCALL4(rt_sigaction, int, signum, const struct sigaction*, act, struct sigaction*, oldact, size_t, sigsetsize) {
    long ret;
    if (sigsetsize != 8) {
        ret = -EINVAL;
    } else {
        ret = sigaction(signum, act, oldact);
    }
    LOG_SYSCALL(ret, "%d, %p, %p, %lu", signum, act, oldact, sigsetsize);
    return ret;
}

DEFINE_LINUX_SYSCALL4(rt_sigprocmask, int, how, const sigset_t*, set, sigset_t*, oldset, size_t, sigsetsize) {
    long ret;
    if (sigsetsize != 8) {
        ret = -EINVAL;
    } else {
        ret = sigprocmask(how, set, oldset);
    }
    LOG_SYSCALL(ret, "%d, %p, %p, %lu", how, set, oldset, sigsetsize);
    return ret;
}
