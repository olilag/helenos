#include <fibril_synch.h>
#include <stddef.h>
#include <task.h>

#include "asm/signal.h"
#include "emu_process.h"
#include "emu_thread.h"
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
        ret = sigprocmask(&thread_of(masq)->sig, how, set, oldset);
    }
    LOG_SYSCALL(ret, "%d, %p, %p, %lu", how, set, oldset, sigsetsize);
    return ret;
}

DEFINE_LINUX_SYSCALL2(kill, int, pid, int, sig) {
    emu_process_t* proc = emu_process_active();
    long ret;

    if (pid != proc->tgid) {
        ret = -ESRCH;
        goto finish;
    }

    ret = signal_raise_process(proc, sig, true);

finish:
    LOG_SYSCALL(ret, "%d, %d", pid, sig);
    return ret;
}

DEFINE_LINUX_SYSCALL2(tkill, int, tid, int, sig) {
    emu_process_t* proc = emu_process_active();
    long ret;

    emu_thread_t* thread = NULL;
    fibril_mutex_lock(&proc->lock);
    list_foreach(proc->threads, process_threads_link, emu_thread_t, t) {
        if (t->tid == tid) {
            thread = t;
            break;
        }
    }
    fibril_mutex_unlock(&proc->lock);

    if (thread == NULL) {
        ret = -ESRCH;
        goto finish;
    }

    ret = signal_raise_thread(&thread->sig, sig);

finish:
    LOG_SYSCALL(ret, "%d, %d", tid, sig);
    return ret;
}

DEFINE_LINUX_SYSCALL3(tgkill, int, tgid, int, tid, int, sig) {
    emu_process_t* proc = emu_process_active();
    long ret;

    if (tgid != proc->tgid) {
        ret = -ESRCH;
        goto finish;
    }

    emu_thread_t* thread = NULL;
    fibril_mutex_lock(&proc->lock);
    list_foreach(proc->threads, process_threads_link, emu_thread_t, t) {
        if (t->tid == tid) {
            thread = t;
            break;
        }
    }
    fibril_mutex_unlock(&proc->lock);

    if (thread == NULL) {
        ret = -ESRCH;
        goto finish;
    }

    ret = signal_raise_thread(&thread->sig, sig);

finish:
    LOG_SYSCALL(ret, "%d, %d, %d", tgid, tid, sig);
    return ret;
}
