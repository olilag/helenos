#include <stdatomic.h>

#include "exit.h"

static atomic_int exit_code = EMU_CONTINUE;

bool emu_exit_try(int rc) {
    int expected = EMU_CONTINUE;
    return atomic_compare_exchange_strong(&exit_code, &expected, rc & 0xff);
}

int emu_rc(void) {
    return atomic_load(&exit_code);
}
