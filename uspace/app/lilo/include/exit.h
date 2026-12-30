#ifndef LILO_EXIT_H
#define LILO_EXIT_H

#include <stdbool.h>

#define EMU_CONTINUE -1

bool emu_exit_try(int rc);
int emu_rc(void);

#endif
