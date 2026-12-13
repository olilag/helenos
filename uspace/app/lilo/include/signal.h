#ifndef LILO_SIGNAL_H
#define LILO_SIGNAL_H

#include <abi/arch/masq.h>
#include <stdbool.h>
#include <time.h>

#include "asm/signal.h"

long sigaction(int sig, const struct sigaction* act, struct sigaction* oldact);
long sigprocmask(int how, const sigset_t* set, sigset_t* oldset);
void sigreturn(masq_t *ctx);

long raise_signal(int sig);

void check_signal(masq_t* context);
bool signal_interrupts(void);
long signal_sleep(const struct timespec* deadline);
void signal_set_temp_mask(sigset_t mask);
void signal_restore_mask(void);

#endif
