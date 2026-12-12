#ifndef LILO_CONSOLE_H
#define LILO_CONSOLE_H

#include <errno.h>
#include <io/console.h>
#include <stdio.h>

#include "tty.h"

errno_t console_reader_init(console_ctrl_t* console, FILE* ofile, tty_t* tty);

extern tty_ops_t tty_ops;

#endif
