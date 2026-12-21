#ifndef LILO_EMU_PROCESS_H
#define LILO_EMU_PROCESS_H

#include <adt/list.h>
#include <fibril_synch.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

#include "signal.h"

typedef struct emu_process {
    fibril_mutex_t lock;
    fibril_condvar_t all_done;
    list_t threads;
    int nthreads;
    int tgid;
    int next_tid;

    fibril_mutex_t signal_lock;
    fibril_condvar_t signal_cv;
    emu_sigaction_t signal_handlers[64];
    atomic_uint_fast64_t signal_pending;
} emu_process_t;

void emu_process_init(int tgid);
emu_process_t* emu_process_active(void);
void emu_process_wake_all(void);
void emu_process_exit_group(int rc);

#endif
