#ifndef KERN_MASQ_H_
#define KERN_MASQ_H_

#include <abi/arch/masq.h>
#include <proc/thread.h>

extern void masq_init(void);
extern void masq_free(thread_t *);
extern bool thread_is_masq(thread_t *);

extern sysarg_t sys_masq(uspace_ptr(masq_t));
extern sysarg_t thread_unmasq(thread_t *thread);

#endif
