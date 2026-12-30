#include <adt/list.h>
#include <as.h>
#include <fibril.h>
#include <fibril_synch.h>
#include <macros.h>
#include <masq.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <str_error.h>

#include "emu_thread.h"
#include "emu_process.h"
#include "exit.h"
#include "futex.h"
#include "syscalls.h"
#include "x86_64-linux-generic/asm/unistd_64.h"

emu_thread_t* emu_thread_create(void) {
    emu_thread_t* thread = calloc(1, sizeof(emu_thread_t));
    if (thread == NULL) {
        return NULL;
    }
    link_initialize(&thread->process_threads_link);

    return thread;
}

void emu_thread_run(emu_thread_t* thread) {
    masq_t* ctx = &thread->ctx;
    bool forked = false;
    masq_t backup_context;

    while (emu_rc() == EMU_CONTINUE) {
        errno_t err = masq(ctx);
        if (err != EOK) {
            fprintf(stderr, "tid %d: masq failed %s (%s)\n", thread->tid, str_error_name(err), str_error(err));
            emu_thread_exit(thread, err, true);
            return;
        }

        const long id = ctx->rax;

        if (id == __NR_exit) {
            int rc = ctx->rdi;
            print_log(ctx, "linux_syscall_exit(%d) = ?\n", rc);
            emu_thread_exit(thread, rc, true);
            return;
        } else if (id == __NR_exit_group) {
            int rc = ctx->rdi;
            print_log(ctx, "linux_syscall_exit_group(%d) = ?\n", rc);
            emu_process_exit_group(rc);
            break;
        } else if (id == __NR_vfork) {
            backup_context = *ctx;
            forked = true;
            // For now return 0. The child should run first
            ctx->rax = 0;
        } else if (id == __NR_rt_sigreturn) {
            /* this will restore ctx to state before signal_handle_pending at the end of this loop,
             * don't modify ctx after sigreturn
             */
            sigreturn(ctx);
        } else if (id < 0 || id >= (long) ARRAY_SIZE(handlers) || handlers[id] == NULL) {
            fprintf(stderr, "Unhandled syscall: %ld\n", id);
            ctx->rax = translate_error_code(-ENOSYS);
        } else {
            assert(!forked || id == __NR_execve);
            ctx->rax = handlers[id](ctx->rdi, ctx->rsi, ctx->rdx, ctx->r10, ctx->r8, ctx->r9, ctx);

            if(forked) {
                forked = false;
                // Previous syscall was execve, the rax holds child pid
                backup_context.rax = ctx->rax;
                ctx = &backup_context;
            }
        }

        if (emu_rc() != EMU_CONTINUE) {
            break;
        }
        signal_handle_pending(ctx);
    }

    emu_thread_exit(thread, 0, false);
}

void emu_thread_exit(emu_thread_t* thread, int rc, bool clear_tid) {
    if (clear_tid && thread->clear_child_tid != 0) {
        *(volatile int*)thread->clear_child_tid = 0;
        futex_wake_addr(thread->clear_child_tid, 1);
    }

    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->lock);
    list_remove(&thread->process_threads_link);
    if (--proc->nthreads == 0) {
        if (emu_rc() == EMU_CONTINUE) {
            emu_exit_try(rc);   /* last thread ended the process */
        }
        fibril_condvar_broadcast(&proc->all_done);
    }
    fibril_mutex_unlock(&proc->lock);
}

errno_t emu_thread_fibril(void* arg) {
    emu_thread_t* t = arg;
    emu_thread_run(t);
    free(t);
    return EOK;
}
