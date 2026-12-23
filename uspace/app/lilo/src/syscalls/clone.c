#include <stdint.h>

#include "emu_process.h"
#include "emu_thread.h"
#include "linux/sched.h"
#include "signal.h"
#include "syscalls.h"

DEFINE_LINUX_SYSCALL5(clone, unsigned long, flags, void*, stack, int*, parent_tid, int*, child_tid, unsigned long, tls) {
    long ret;
    const int req = CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM;
    emu_process_t* proc = emu_process_active();

    if ((flags & req) != req) {
        ret = -ENOSYS;
        goto finish;
    }

    emu_thread_t* parent = thread_of(masq);
    emu_thread_t* child = emu_thread_create();
    if (child == NULL) {
        ret = -ENOMEM;
        goto finish;
    }

    child->ctx = *masq;                 /* rcx = resume rip, so the child continues after the syscall */
    child->ctx.rax = 0;
    if (stack != 0) {
        child->ctx.rsp = (uint64_t)stack;
    }
    if (flags & CLONE_SETTLS) {
        child->ctx.fsbase = tls;
    }
    signal_thread_init(&child->sig, &parent->sig);

    fibril_mutex_lock(&proc->lock);
    child->tid = proc->next_tid++;
    list_append(&child->process_threads_link, &proc->threads);
    proc->nthreads++;
    fibril_mutex_unlock(&proc->lock);

    if (flags & CLONE_PARENT_SETTID) {
        *parent_tid = child->tid;
    }
    if (flags & CLONE_CHILD_SETTID) {
        *child_tid = child->tid;
    }
    if (flags & CLONE_CHILD_CLEARTID) {
        child->clear_child_tid = (uint64_t)child_tid;
    }

    fid_t f = fibril_create(emu_thread_fibril, child);
    if (f == NULL) {
        fibril_mutex_lock(&proc->lock);
        list_remove(&child->process_threads_link);
        proc->nthreads--;
        fibril_mutex_unlock(&proc->lock);
        ret = -ENOMEM;
        goto finish;
    }

    fibril_add_ready(f);
    ret = child->tid;

finish:
    LOG_SYSCALL(ret, "%lu, %p, %p, %p, %lx", flags, stack, parent_tid, child_tid, tls);
    return ret;
}
