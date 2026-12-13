#include <stdatomic.h>

#include "exit.h"

static atomic_int m_rc = -1;

void emu_exit(int rc) {
    atomic_store(&m_rc, rc);
}

int emu_rc(void) {
    return atomic_load(&m_rc);
}
