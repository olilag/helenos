#include <adt/list.h>
#include <fibril_synch.h>

#include "emu_process.h"
#include "exit.h"
#include "futex.h"
#include "signal.h"
#include "tty.h"

static emu_process_t emu_process;

void emu_process_init(int tgid) {
    fibril_mutex_initialize(&emu_process.signal_lock);
    fibril_condvar_initialize(&emu_process.signal_cv);
    fibril_mutex_initialize(&emu_process.lock);
    fibril_condvar_initialize(&emu_process.all_done);
    list_initialize(&emu_process.threads);
    emu_process.tgid = tgid;
    emu_process.next_tid = tgid + 1;
    emu_process.nthreads = 0;
}

emu_process_t* emu_process_active(void) {
    return &emu_process;
}

void emu_process_exit_group(int rc) {
    if (!emu_exit_try(rc)) {
        return;
    }

    emu_process_wake_all();
}

void emu_process_wake_all(void) {
    fibril_mutex_lock(&emu_process.signal_lock);
    fibril_condvar_broadcast(&emu_process.signal_cv);
    fibril_mutex_unlock(&emu_process.signal_lock);

    futex_kick_all();
    tty_wake_all();
}
