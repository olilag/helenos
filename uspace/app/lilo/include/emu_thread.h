#ifndef LILO_EMU_THREAD_H
#define LILO_EMU_THREAD_H

#include <abi/arch/masq.h>
#include <adt/list.h>
#include <fibril_synch.h>
#include <member.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "signal.h"

typedef struct emu_thread emu_thread_t;

struct emu_thread {
    masq_t ctx;
    link_t process_threads_link;
    int tid;
    uint64_t clear_child_tid;

    emu_sigstate_t sig;
};

emu_thread_t* emu_thread_create(void);
void emu_thread_run(emu_thread_t* thread);
void emu_thread_exit(emu_thread_t* thread, int rc, bool clear_tid);
errno_t emu_thread_fibril(void* arg);

static inline emu_thread_t* thread_of(masq_t* m) {
    return member_to_inst(m, emu_thread_t, ctx);
}

#endif
