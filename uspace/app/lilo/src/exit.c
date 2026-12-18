#include <stdatomic.h>

#include "exit.h"

static atomic_int exit_code = -1;

bool emu_exit_try(int rc) {
    int expected = -1;
    return atomic_compare_exchange_strong(&exit_code, &expected, rc & 0xff);
}

int emu_rc(void) {
    return atomic_load(&exit_code);
}
