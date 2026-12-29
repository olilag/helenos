#include <abi/arch/masq.h>
#include <errno.h>
#include <fibril_synch.h>
#include <mem.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <task.h>
#include <time.h>

#include "asm/siginfo.h"
#include "asm/signal.h"
#include "asm/sigcontext.h"
#include "asm/ucontext.h"
#include "emu_process.h"
#include "emu_thread.h"
#include "exit.h"
#include "futex.h"
#include "signal.h"
#include "tty.h"

static void default_sa_handler(int sig) {
    switch (sig) {
    case SIGCHLD:
    case SIGCONT:
    case SIGSTOP:
    case SIGTSTP:
    case SIGTTIN:
    case SIGTTOU:
    case SIGURG:
    case SIGWINCH:
        /* ignored */
        break;
    default:
        emu_process_exit_group(128 + sig);
    }
}

static bool sig_in_range(int sig) {
    return sig >= 1 && sig <= 64;
}

static uint64_t deliverable(emu_sigstate_t* st) {
    emu_process_t* proc = emu_process_active();
    return (atomic_load(&st->pending) | atomic_load(&proc->signal_pending)) & ~atomic_load(&st->mask);
}

long sigaction(int sig, const struct sigaction* act, struct sigaction* oldact) {
    if (!sig_in_range(sig)) {
        return -EINVAL;
    }

    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->signal_lock);

    if (oldact != NULL) {
        emu_sigaction_t* old = &proc->signal_handlers[sig - 1];
        oldact->sa_handler = old->sa_handler;
        oldact->sa_flags = old->sa_flags;
        oldact->sa_mask = old->sa_mask;
        if (old->sa_flags & SA_RESTORER) {
            oldact->sa_restorer = old->sa_restorer;
        }
    }

    if (act != NULL) {
        if (sig == SIGKILL || sig == SIGSTOP) {
            fibril_mutex_unlock(&proc->signal_lock);
            return -EINVAL;
        }

        emu_sigaction_t* new = &proc->signal_handlers[sig - 1];
        new->sa_handler = act->sa_handler;
        new->sa_flags = act->sa_flags;
        new->sa_mask = act->sa_mask;
        if (act->sa_flags & SA_RESTORER) {
            new->sa_restorer = act->sa_restorer;
        }
    }

    fibril_mutex_unlock(&proc->signal_lock);

    return 0;
}

#define SIGBIT(s)    (UINT64_C(1) << ((s) - 1))
#define UNBLOCKABLE  (SIGBIT(SIGKILL) | SIGBIT(SIGSTOP))

long sigprocmask(emu_sigstate_t* st, int how, const sigset_t* set, sigset_t* oldset) {
    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->signal_lock);

    if (oldset != NULL) {
        *oldset = atomic_load(&st->mask);
    }

    if (set != NULL) {
        switch (how) {
        case SIG_BLOCK: {
            sigset_t m = atomic_load(&st->mask) | (*set & ~UNBLOCKABLE);
            atomic_store(&st->mask, m);
            break;
        }
        case SIG_UNBLOCK: {
            sigset_t m = atomic_load(&st->mask) & ~*set;
            atomic_store(&st->mask, m);
            break;
        }
        case SIG_SETMASK:
            atomic_store(&st->mask, *set & ~UNBLOCKABLE);
            break;
        default:
            fibril_mutex_unlock(&proc->signal_lock);
            return -EINVAL;
        }
    }

    fibril_mutex_unlock(&proc->signal_lock);

    return EOK;
}

static void raise_signal(emu_process_t* proc, atomic_uint_fast64_t* pending, int sig, bool interrupt_tty) {
    fibril_mutex_lock(&proc->signal_lock);
    atomic_fetch_or(pending, SIGBIT(sig));
    fibril_condvar_broadcast(&proc->signal_cv);
    fibril_mutex_unlock(&proc->signal_lock);

    if (interrupt_tty) {
        tty_wake_all();
    }
    futex_kick_all();
}

long signal_raise_process(emu_process_t* proc, int sig, bool interrupt_tty) {
    if (!sig_in_range(sig)) {
        return -EINVAL;
    }

    raise_signal(proc, &proc->signal_pending, sig, interrupt_tty);

    return EOK;
}

long signal_raise_thread(emu_sigstate_t* st, int sig) {
    if (!sig_in_range(sig)) {
        return -EINVAL;
    }

    emu_process_t* proc = emu_process_active();
    raise_signal(proc, &st->pending, sig, true);

    return EOK;
}

#define FOR_REGS(X) X(r8) X(r9) X(r10) X(r11) X(r12) X(r13) X(r14) X(r15) \
    X(rdi) X(rsi) X(rbp) X(rbx) X(rdx) X(rax) X(rcx) X(rsp)

struct rt_frame {
    void (*pretcode)(void);
    struct ucontext uc;
    siginfo_t info;
};

static bool deliver_signal(masq_t* ctx, emu_sigstate_t* st, int sig) {
    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->signal_lock);
    emu_sigaction_t sa = proc->signal_handlers[sig - 1];
    if ((sa.sa_flags & SA_RESETHAND) && sa.sa_handler != SIG_IGN) {
        proc->signal_handlers[sig - 1].sa_handler = SIG_DFL;
    }
    fibril_mutex_unlock(&proc->signal_lock);

    if (sa.sa_handler == SIG_IGN) {
        return false;
    }
    if (sa.sa_handler == SIG_DFL) {
        default_sa_handler(sig);
        return false;
    }
    if (!(sa.sa_flags & SA_RESTORER)) {
        emu_process_exit_group(128 + SIGSEGV);  /* x86_64 needs a restorer */
        return false;
    }

    fibril_mutex_lock(&proc->signal_lock);
    sigset_t old_mask = st->restore_saved_mask ? st->saved_mask : atomic_load(&st->mask);
    st->restore_saved_mask = false;
    sigset_t m = atomic_load(&st->mask) | sa.sa_mask;
    if (!(sa.sa_flags & SA_NODEFER)) {
        m |= SIGBIT(sig);
    }
    atomic_store(&st->mask, m & ~UNBLOCKABLE);
    fibril_mutex_unlock(&proc->signal_lock);

    uintptr_t sp = ctx->rsp - 128;              /* red zone */
    sp = (sp - 512) & ~(uintptr_t) 63;
    void* fpstate = (void*) sp;
    sp = ((sp - sizeof(struct rt_frame)) & ~(uintptr_t) 15) - 8;

    struct rt_frame* f = (void*) sp;
    memset(f, 0, sizeof(*f));
    f->pretcode = sa.sa_restorer;
    f->info.si_signo = sig;                     /* si_code 0 = SI_USER */

    #define SAVE(r) f->uc.uc_mcontext.r = ctx->r;
    FOR_REGS(SAVE)

    f->uc.uc_mcontext.rip = ctx->rcx;
    f->uc.uc_mcontext.eflags = ctx->r11;
    memcpy(fpstate, ctx->fpu, sizeof(ctx->fpu));
    f->uc.uc_mcontext.fpstate = fpstate;
    f->uc.uc_sigmask = old_mask;

    ctx->rsp = sp;
    ctx->rcx = (uintptr_t) sa.sa_handler;       /* where we resume */
    ctx->rdi = sig;
    ctx->rsi = (uintptr_t) &f->info;
    ctx->rdx = (uintptr_t) &f->uc;
    ctx->rax = 0;

    return true;
}

void signal_handle_pending(masq_t* ctx) {
    emu_process_t* proc = emu_process_active();
    emu_sigstate_t* st = &thread_of(ctx)->sig;

    while (deliverable(st) != 0) {                 /* fast path: no lock */
        int sig = 0;
        fibril_mutex_lock(&proc->signal_lock);
        uint64_t ready = deliverable(st);          /* recheck under lock */
        if (ready != 0) {
            sig = __builtin_ctzll(ready) + 1;
            if (atomic_load(&st->pending) & SIGBIT(sig)) {
                atomic_fetch_and(&st->pending, ~SIGBIT(sig));
            } else {
                atomic_fetch_and(&proc->signal_pending, ~SIGBIT(sig));
            }
        }
        fibril_mutex_unlock(&proc->signal_lock);

        if (sig == 0 || deliver_signal(ctx, st, sig)) {
            break;
        }
    }
    signal_restore_mask(st);
}

void sigreturn(masq_t* ctx) {
    emu_process_t* proc = emu_process_active();
    emu_sigstate_t* st = &thread_of(ctx)->sig;
    struct ucontext* uc = (void*)ctx->rsp;    /* restorer's rsp */
    struct sigcontext* sc = &uc->uc_mcontext;

    fibril_mutex_lock(&proc->signal_lock);
    atomic_store(&st->mask, uc->uc_sigmask & ~UNBLOCKABLE);
    fibril_mutex_unlock(&proc->signal_lock);

    #define RESTORE(r) ctx->r = sc->r;
    FOR_REGS(RESTORE)

    ctx->rcx = sc->rip;                         /* overrides restored rcx */
    if (sc->fpstate != 0) {
        memcpy(ctx->fpu, sc->fpstate, sizeof(ctx->fpu));
    }
}

static bool signal_interrupts_locked(emu_sigstate_t* st) {
    if (emu_rc() != -1) {
        return true;
    }

    emu_process_t* proc = emu_process_active();
    bool result = false;
    uint64_t ready = deliverable(st);
    for (; ready != 0; ready &= ready - 1) {
        int sig = __builtin_ctzll(ready) + 1;
        void (*h)(int) = proc->signal_handlers[sig - 1].sa_handler;
        bool ignored = h == SIG_IGN || (h == SIG_DFL &&
            (sig == SIGCHLD || sig == SIGURG || sig == SIGWINCH || sig == SIGCONT ||
             sig == SIGSTOP || sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU));
        if (!ignored) {
            result = true;
            break;
        }
    }

    return result;
}

bool signal_interrupts(emu_sigstate_t* st) {
    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->signal_lock);
    bool result = signal_interrupts_locked(st);
    fibril_mutex_unlock(&proc->signal_lock);
    return result;
}

long signal_sleep(emu_sigstate_t* st, const struct timespec* deadline) {
    long ret = 0;
    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->signal_lock);

    while (true) {
        if (signal_interrupts_locked(st)) {
            ret = -EINTR;
            break;
        }
        if (deadline == NULL) {
            fibril_condvar_wait(&proc->signal_cv, &proc->signal_lock);
            continue;
        }

        struct timespec now;
        getuptime(&now);
        nsec_t left = ts_sub_diff(deadline, &now);
        if (left <= 0) {
            break;
        }
        /* round up: a timeout of 0 would mean "no timeout" */
        fibril_condvar_wait_timeout(&proc->signal_cv, &proc->signal_lock, (left + 999) / 1000);
    }

    fibril_mutex_unlock(&proc->signal_lock);
    return ret;
}

void signal_set_temp_mask(emu_sigstate_t* st, sigset_t mask) {
    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->signal_lock);
    st->saved_mask = atomic_load(&st->mask);
    st->restore_saved_mask = true;
    atomic_store(&st->mask, mask & ~UNBLOCKABLE);
    fibril_mutex_unlock(&proc->signal_lock);
}

void signal_restore_mask(emu_sigstate_t* st) {
    emu_process_t* proc = emu_process_active();
    fibril_mutex_lock(&proc->signal_lock);
    if (st->restore_saved_mask) {
        atomic_store(&st->mask, st->saved_mask);
        st->restore_saved_mask = false;
    }
    fibril_mutex_unlock(&proc->signal_lock);
}

void signal_thread_init(emu_sigstate_t* child, emu_sigstate_t* parent) {
    uint64_t mask = atomic_load(&parent->mask);
    atomic_store(&child->mask, mask);
}
