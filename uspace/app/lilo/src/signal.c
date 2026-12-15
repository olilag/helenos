#include <abi/arch/masq.h>
#include <errno.h>
#include <fibril_synch.h>
#include <mem.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <task.h>
#include <time.h>

#include "asm/siginfo.h"
#include "asm/signal.h"
#include "asm/sigcontext.h"
#include "asm/ucontext.h"
#include "exit.h"
#include "signal.h"

typedef struct {
    void (*sa_handler)(int);
    sigset_t sa_mask;
    unsigned int sa_flags;
    void (*sa_restorer)(void);
} emu_sigaction_t;

static FIBRIL_MUTEX_INITIALIZE(signal_lock);
static FIBRIL_CONDVAR_INITIALIZE(signal_cv);

static sigset_t signal_mask = 0;
static atomic_uint_fast64_t pending = 0;

static sigset_t saved_mask;
static bool restore_saved_mask = false;

#define DEFAULT_HANDLER { .sa_handler = SIG_DFL, .sa_mask = 0, .sa_flags = 0, .sa_restorer = NULL, }

static emu_sigaction_t signal_actions[64] = {
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
    DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER, DEFAULT_HANDLER,
};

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
        emu_exit(128 + sig);
    }
}

static bool sig_in_range(int sig) {
    return sig >= 1 && sig <= 64;
}

long sigaction(int sig, const struct sigaction* act, struct sigaction* oldact) {
    if (!sig_in_range(sig)) {
        return -EINVAL;
    }

    fibril_mutex_lock(&signal_lock);

    if (oldact != NULL) {
        emu_sigaction_t* old = &signal_actions[sig - 1];
        oldact->sa_handler = old->sa_handler;
        oldact->sa_flags = old->sa_flags;
        oldact->sa_mask = old->sa_mask;
        if (old->sa_flags & SA_RESTORER) {
            oldact->sa_restorer = old->sa_restorer;
        }
    }

    if (act != NULL) {
        if (sig == SIGKILL || sig == SIGSTOP) {
            fibril_mutex_unlock(&signal_lock);
            return -EINVAL;
        }

        emu_sigaction_t* new = &signal_actions[sig - 1];
        new->sa_handler = act->sa_handler;
        new->sa_flags = act->sa_flags;
        new->sa_mask = act->sa_mask;
        if (act->sa_flags & SA_RESTORER) {
            new->sa_restorer = act->sa_restorer;
        }
    }

    fibril_mutex_unlock(&signal_lock);

    return 0;
}

#define SIGBIT(s)    (UINT64_C(1) << ((s) - 1))
#define UNBLOCKABLE  (SIGBIT(SIGKILL) | SIGBIT(SIGSTOP))

long sigprocmask(int how, const sigset_t* set, sigset_t* oldset) {
    fibril_mutex_lock(&signal_lock);

    if (oldset != NULL) {
        *oldset = signal_mask;
    }

    if (set != NULL) {
        switch (how) {
        case SIG_BLOCK:
            if (*set & UNBLOCKABLE) {
                fibril_mutex_unlock(&signal_lock);
                return -EINVAL;
            }
            signal_mask |= *set;
            break;
        case SIG_UNBLOCK:
            signal_mask &= ~*set;
            break;
        case SIG_SETMASK:
            if (*set & UNBLOCKABLE) {
                fibril_mutex_unlock(&signal_lock);
                return -EINVAL;
            }
            signal_mask = *set;
            break;
        default:
            fibril_mutex_unlock(&signal_lock);
            return -EINVAL;
        }
    }

    fibril_mutex_unlock(&signal_lock);

    return 0;
}

long raise_signal(int sig) {
    if (!sig_in_range(sig)) {
        return -EINVAL;
    }

    fibril_mutex_lock(&signal_lock);
    atomic_fetch_or(&pending, UINT64_C(1) << (sig - 1));
    fibril_condvar_broadcast(&signal_cv);
    fibril_mutex_unlock(&signal_lock);

    return 0;
}

#define FOR_REGS(X) X(r8) X(r9) X(r10) X(r11) X(r12) X(r13) X(r14) X(r15) \
    X(rdi) X(rsi) X(rbp) X(rbx) X(rdx) X(rax) X(rcx) X(rsp)

struct rt_frame {
    void (*pretcode)(void);
    struct ucontext uc;
    siginfo_t info;
};

static bool deliver_signal(masq_t* ctx, int sig) {
    fibril_mutex_lock(&signal_lock);
    emu_sigaction_t sa = signal_actions[sig - 1];
    if ((sa.sa_flags & SA_RESETHAND) && sa.sa_handler != SIG_IGN) {
        signal_actions[sig - 1].sa_handler = SIG_DFL;
    }
    fibril_mutex_unlock(&signal_lock);

    if (sa.sa_handler == SIG_IGN) {
        return false;
    }
    if (sa.sa_handler == SIG_DFL) {
        default_sa_handler(sig);
        return false;
    }
    if (!(sa.sa_flags & SA_RESTORER)) {
        exit(128 + SIGSEGV);  /* x86_64 needs a restorer */
    }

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
    f->uc.uc_sigmask = restore_saved_mask ? saved_mask : signal_mask;
    restore_saved_mask = false;

    signal_mask |= sa.sa_mask;
    if (!(sa.sa_flags & SA_NODEFER)) {
        signal_mask |= SIGBIT(sig);
    }
    signal_mask &= ~UNBLOCKABLE;

    ctx->rsp = sp;
    ctx->rcx = (uintptr_t) sa.sa_handler;       /* where we resume */
    ctx->rdi = sig;
    ctx->rsi = (uintptr_t) &f->info;
    ctx->rdx = (uintptr_t) &f->uc;
    ctx->rax = 0;

    return true;
}

void check_signal(masq_t* context) {
    uint64_t ready;
    while ((ready = atomic_load(&pending) & ~signal_mask) != 0) {
        int sig = __builtin_ctzll(ready) + 1;
        atomic_fetch_and(&pending, ~(UINT64_C(1) << (sig - 1)));

        if (deliver_signal(context, sig)) {
            break;
        }
    }

    signal_restore_mask();
}

void sigreturn(masq_t* ctx) {
    struct ucontext* uc = (void*) ctx->rsp;    /* restorer's rsp */
    struct sigcontext* sc = &uc->uc_mcontext;

    signal_mask = uc->uc_sigmask & ~UNBLOCKABLE;

    #define RESTORE(r) ctx->r = sc->r;
    FOR_REGS(RESTORE)
    ctx->rcx = sc->rip;                         /* overrides restored rcx */
    if (sc->fpstate != 0) {
        memcpy(ctx->fpu, sc->fpstate, sizeof(ctx->fpu));
    }
}

static bool signal_interrupts_locked(void) {
    bool result = false;

    uint64_t ready = atomic_load(&pending) & ~signal_mask;
    for (; ready != 0; ready &= ready - 1) {
        int sig = __builtin_ctzll(ready) + 1;
        void (*h)(int) = signal_actions[sig - 1].sa_handler;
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

bool signal_interrupts(void) {
    fibril_mutex_lock(&signal_lock);
    bool result = signal_interrupts_locked();
    fibril_mutex_unlock(&signal_lock);
    return result;
}

long signal_sleep(const struct timespec* deadline) {
    long ret = 0;
    fibril_mutex_lock(&signal_lock);

    while (true) {
        if (signal_interrupts_locked()) {
            ret = -EINTR;
            break;
        }
        if (deadline == NULL) {
            fibril_condvar_wait(&signal_cv, &signal_lock);
            continue;
        }

        struct timespec now;
        getuptime(&now);
        nsec_t left = ts_sub_diff(deadline, &now);
        if (left <= 0) {
            break;
        }
        /* round up: a timeout of 0 would mean "no timeout" */
        fibril_condvar_wait_timeout(&signal_cv, &signal_lock, (left + 999) / 1000);
    }

    fibril_mutex_unlock(&signal_lock);
    return ret;
}

void signal_set_temp_mask(sigset_t mask) {
    fibril_mutex_lock(&signal_lock);
    saved_mask = signal_mask;
    restore_saved_mask = true;
    signal_mask = mask & ~UNBLOCKABLE;
    fibril_mutex_unlock(&signal_lock);
}

void signal_restore_mask(void) {
    if (restore_saved_mask) {
        signal_mask = saved_mask;
        restore_saved_mask = false;
    }
}
