#include <abi/arch/masq.h>
#include <arch/fpu_context.h>
#include <errno.h>
#include <mem.h>
#include <mm/slab.h>
#include <proc/thread.h>
#include <proc/masq.h>
#include <stdbool.h>
#include <syscall/copy.h>

static slab_cache_t *masq_cache;

void masq_init(void) {
	masq_cache = slab_cache_create("masq_t", sizeof(masq_t), 16, NULL, NULL, 0);
}

static masq_t *masq_get(thread_t *thread) {
	if (thread->masq == NULL) {
		masq_t *s = slab_alloc(masq_cache, FRAME_ATOMIC);
		if (s == NULL) {
			return NULL;
		}
		thread->masq = s;
	}
	return thread->masq;
}

void masq_free(thread_t *thread) {
	if (thread->masq != NULL) {
		slab_free(masq_cache, thread->masq);
	}
}

static void u64swap(uint64_t *a, uint64_t *b){
	uint64_t tmp = *a;
	*a = *b;
	*b = tmp;
}

static void masq2istate(masq_t *m, istate_t *istate){
	u64swap(&istate->rax, &m->rax);
	u64swap(&istate->rbx, &m->rbx);
	u64swap(&istate->rcx, &m->rcx); // New RIP!!
	u64swap(&istate->rdx, &m->rdx);
	u64swap(&istate->rsi, &m->rsi);
	u64swap(&istate->rsp, &m->rsp);
	u64swap(&istate->rdi, &m->rdi);
	u64swap(&istate->rbp, &m->rbp);
	u64swap(&istate->r8 , &m->r8);
	u64swap(&istate->r9 , &m->r9);
	u64swap(&istate->r10, &m->r10);
	//istate->r11 = m->r11; // Destroyed by the syscall instruction
	u64swap(&istate->r12, &m->r12);
	u64swap(&istate->r13, &m->r13);
	u64swap(&istate->r14, &m->r14);
	u64swap(&istate->r15, &m->r15);
	u64swap(&istate->alignment, &m->fsbase);
}

/**
 * The purpose of masquerade syscall is to transfer the control to different
 * place in the address space and trap the syscalls. Once the syscall is trapped,
 * the syscall returns and the masq struct contains the context from the trapped
 * location.
 *
 * @todo Sanitize the userspace pointer *a1 to prevent invalid memory accesses
 *          in the kernel.
 *
 * @param masq Pointer to the masq struct
 * @retval 0 On success
 */
sysarg_t sys_masq(uspace_ptr(masq_t) masq) {
	masq_t *thread_masq = masq_get(THREAD);
	if (thread_masq == NULL) {
		return ENOMEM;
	}
	const errno_t cr = copy_from_uspace(thread_masq, masq, sizeof(masq_t));
	if (cr != EOK) {
		return cr;
	}
	// The istate pointer should be obtained by the istate_get(), but this
	// function returns some nonsense
	istate_t *istate = (void*)THREAD->arch.kstack_rsp;
	THREAD->is_masq = true;
	masq2istate(thread_masq, istate);
	thread_masq->reserved = masq;
	istate->error_word = 0x1;
#ifdef CONFIG_FPU
#ifdef CONFIG_FPU_LAZY
	irq_spinlock_lock(&CPU->fpu_lock, true);
#endif
	fpu_context_t tmp = THREAD->fpu_context;
	memcpy(THREAD->fpu_context.fpu, thread_masq->fpu, sizeof(thread_masq->fpu));
	memcpy(thread_masq->fpu, tmp.fpu, sizeof(thread_masq->fpu));
#ifdef CONFIG_FPU_LAZY
	irq_spinlock_unlock(&CPU->fpu_lock, true);
#endif
#endif
	return EOK;
}

/**
 * @brief Determine whether this thread's syscalls are masqueraded
 *
 * @param thread
 *
 * @retval true When masqueraded
 * @retval false When not
 */
bool thread_is_masq(thread_t *thread) {
	return thread->is_masq;
}

/**
 * @brief End syscall masquerade
 *
 * Restore the userspace thread state from the point before calling a SYS_MASQ
 * syscall.
 * Store the current userspace thread state to a struct and pass it back to the
 * userspace.
 */
sysarg_t thread_unmasq(thread_t *thread) {
	istate_t *istate = (istate_t*)thread->arch.kstack_rsp;
	const sysarg_t uptr = thread->masq->reserved;
	masq2istate(thread->masq, istate);
#ifdef CONFIG_FPU
#ifdef CONFIG_FPU_LAZY
	irq_spinlock_lock(&CPU->fpu_lock, true);
#endif
	fpu_context_t tmp = thread->fpu_context;
	memcpy(thread->fpu_context.fpu, thread->masq->fpu, sizeof(thread->masq->fpu));
	memcpy(thread->masq->fpu, tmp.fpu, sizeof(thread->masq->fpu));
#ifdef CONFIG_FPU_LAZY
	irq_spinlock_unlock(&CPU->fpu_lock, true);
#endif
#endif
	const errno_t rc = copy_to_uspace(uptr, thread->masq, sizeof(masq_t));
	// Although we handle this correctly here, nasty things can still happen.
	// The copy may fail only in case of invalid masq state in which case the
	// return value to the userspace may be whatever...
	istate->rax = rc;   /* error_word == 1 will overwrite rax with istate->rax */
	if (rc != EOK) {
		return rc;
	}
	thread->is_masq = false;
	// The error word is misused to signal the full context update!!
	// Do not remove
	istate->error_word = 0x1;
	return EOK;
}
