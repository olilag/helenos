/*
 * Copyright (c) 2021 Vit Kabele
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * - Redistributions of source code must retain the above copyright
 *   notice, this list of conditions and the following disclaimer.
 * - Redistributions in binary form must reproduce the above copyright
 *   notice, this list of conditions and the following disclaimer in the
 *   documentation and/or other materials provided with the distribution.
 * - The name of the author may not be used to endorse or promote products
 *   derived from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
 * IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
 * INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
 * NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
 * THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/** @addtogroup lilo
 * @{
 */
/**
 * @file
 */

/* ------------------------- FILE INCLUSION --------------------------------- */

#include <abi/arch/masq.h>
#include <as.h>
#include <assert.h>
#include <elf/elf_mod.h>
#include <errno.h>
#include <fibril.h>
#include <fibril_synch.h>
#include <getopt.h>
#include <malloc.h>
#include <masq.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <str.h>
#include <str_error.h>
#include <task.h>
#include <timeint.h>

#include "emu_process.h"
#include "emu_thread.h"
#include "exit.h"
#include "files.h"
#include "linux/auxvec.h"
#include "signal.h"
#include "syscalls.h"
#include "x86_64-linux-generic/asm/unistd_64.h"

/* ------------------------- MACROS ----------------------------------------- */

#define STACK_SIZE (4 * 1024 * 1024)
#define SYSCALL_ENTRY(name) [__NR_##name] = sys_##name

/* ------------------------- TYPE DECLARATIONS ------------------------------ */

typedef struct {
    long int a_type; /* Entry type */
    union {
        long int a_val;      /* Integer value */
        void *a_ptr;         /* Pointer value */
        void (*a_fcn)(void); /* Function pointer value */
    } a_un;
} auxv_t;

/* ------------------------- EXTERNAL FUNCTION DECLARATIONS ----------------- */

extern void run_tests(void);

/* ------------------------- LOCAL FUNCTION DECLARATIONS -------------------- */

static int run_prog(int argc, char **argv);
static void *auxv_create(void *auxv, int argc, char **argv_p, char **envp_p);

/* ------------------------- OBJECT DEFINITIONS ----------------------------- */

#undef __syscall_entry
#define __syscall_entry(name) SYSCALL_ENTRY(name),

const syscall_handler_t handlers[334] = {
#include "syscalls.in"
};

static uint8_t random[16] = {
    0xde, 0xad, 0xbe, 0xef, 0xca, 0xfe, 0xfe, 0xed,
    0xde, 0xad, 0xbe, 0xef, 0xca, 0xfe, 0xfe, 0xed,
};

int verbose = 0;

/* ------------------------- PUBLIC FUNCTION DEFINITIONS -------------------- */

FIBRIL_MUTEX_INITIALIZE(print_lock);
FILE* print_file;

void print_log(masq_t* ctx, const char* fmt, ...) {
    if (verbose != 1) {
        return;
    }

    if (print_file == NULL) {
        return;
    }

    va_list args;
    va_start(args, fmt);

    fibril_mutex_lock(&print_lock);
    emu_process_t* proc = emu_process_active();
    if (ctx != NULL && proc->nthreads > 1) {
        emu_thread_t* thread = thread_of(ctx);
        fprintf(print_file, "[tid %d] ", thread->tid);
    }
    vfprintf(print_file, fmt, args);
    fibril_mutex_unlock(&print_lock);

    va_end(args);
}

int main(int argc, char *argv[]) {
    if (argc == 1) {
        printf("Running tests\n");
        run_tests();
    } else {
        int c;

        while ((c = getopt(argc, argv, "+o:")) != -1) {
            switch (c) {
            case 'o':
                print_file = fopen(optarg, "w");
                verbose = 1;
                break;
            default:
                printf("Usage: %s [-o] <output file> executable [args...]\n", argv[0]);
                return 1;
            }
        }

        if (optind >= argc) {
            printf("Missing executable\n");
            return 1;
        }

        run_prog(argc - optind, &argv[optind]);
    }

    return 0;
}

static void *auxv_create(void *auxv_p, int argc, char *argv_p[], char *envp_p[]) {
    int envc = 0;
    while (envp_p[envc] != NULL) {
        envc++;
    }

    /* argc, argv[], NULL, envp[], NULL = argc + envc + 3 words.
     * Pad so the final stack pointer is 16-byte aligned. */
    uintptr_t top = (uintptr_t) auxv_p & ~(uintptr_t) 15;
    if ((argc + envc + 3) % 2 != 0) {
        top -= 8;
    }

    auxv_t *auxv = (auxv_t *) top;
    auxv[-1].a_type = AT_NULL;
    auxv[-2] = (auxv_t){.a_type = AT_RANDOM, .a_un.a_ptr = &random};
    auxv[-3] = (auxv_t){.a_type = AT_EGID, .a_un.a_val = 0};
    auxv[-4] = (auxv_t){.a_type = AT_GID, .a_un.a_val = 0};
    auxv[-5] = (auxv_t){.a_type = AT_EUID, .a_un.a_val = 0};
    auxv[-6] = (auxv_t){.a_type = AT_UID, .a_un.a_val = 0};

    uintptr_t *sp = (uintptr_t *) &auxv[-6];

    *--sp = 0;                          /* end of envp */
    for (int i = envc - 1; i >= 0; i--) {
        *--sp = (uintptr_t) envp_p[i];
    }

    *--sp = 0;                          /* end of argv */
    for (int i = argc - 1; i >= 0; i--) {
        *--sp = (uintptr_t) argv_p[i];
    }

    *--sp = argc;
    return sp;
}

/**
 * @brief Load and run the guest program
 *
 * @param argc Argument count of the guest program
 * @param argv Values of the guest's program arguments
 *
 * @returns The guest's program exit value
 */
static int run_prog(int argc, char **argv) {
    elf_finfo_t finfo;
    eld_flags_t flags = 0;
    const char *filename = argv[0];
    errno_t err = elf_load_file_name(filename, flags, &finfo);
    switch(err){
    case EIO:
        printf("Executable file not found: %s\n", filename);
        return err;
    case ENOMEM:
        printf("Failed loading the executable to the memory\n");
        return err;
    case EOK:
        print_log(NULL, "Loaded %s at %p\n", filename, finfo.base);
        break;
    default:
        printf("Error code %d while loading %s\n", err, filename);
        return err;
    }

    fibril_enable_multithreaded();
    int main_tid = task_get_id();
    emu_process_init(main_tid);

    err = files_init();
    if (err != EOK) {
        return err;
    }

    uint8_t* emu_main_stack = as_area_create(AS_AREA_ANY, STACK_SIZE, AS_AREA_READ | AS_AREA_WRITE | AS_AREA_CACHEABLE | AS_AREA_GUARD | AS_AREA_LATE_RESERVE, AS_AREA_UNPAGED);
    if (emu_main_stack == AS_MAP_FAILED) {
        return ENOMEM;
    }

    static char env_term[] = "TERM=lilo";
    static char env_home[] = "HOME=/";
    static char env_terminfo[] = "TERMINFO=/lib/terminfo";
    static char *guest_env[] = { env_term, env_home, env_terminfo, NULL };

    masq_t context = {
        .fsbase = (uint64_t) memalign(PAGE_SIZE, PAGE_SIZE),
        .rcx = (uint64_t) finfo.entry,
        // Create the AUXV (https://www.elttam.com/blog/playing-with-canaries/)
        // http://articles.manugarg.com/aboutelfauxiliaryvectors
        // https://refspecs.linuxfoundation.org/LSB_1.3.0/IA64/spec/auxiliaryvector.html
        .rsp = (uint64_t) auxv_create(&emu_main_stack[STACK_SIZE], argc, argv, guest_env)
    };

    emu_thread_t* emu_main_thread = emu_thread_create();
    if (emu_main_thread == NULL) {
        as_area_destroy(emu_main_stack);
        files_done();
        return ENOMEM;
    }
    emu_main_thread->ctx = context;
    emu_main_thread->tid = main_tid;

    emu_process_t* proc = emu_process_active();
    list_append(&emu_main_thread->process_threads_link, &proc->threads);
    proc->nthreads = 1;

    emu_thread_run(emu_main_thread);

    fibril_mutex_lock(&proc->lock);
    while (proc->nthreads > 0) {
        errno_t e = fibril_condvar_wait_timeout(&proc->all_done, &proc->lock, MSEC2USEC(500));
        if (e == ETIMEOUT && emu_rc() != EMU_CONTINUE) {
            break;
        }
    }
    bool clean = (proc->nthreads == 0);
    fibril_mutex_unlock(&proc->lock);

    int rc = emu_rc();
    fprintf(stderr, "exit(%d)\n", rc);
    files_done();

    if (clean) {
        free(emu_main_thread);
        as_area_destroy(emu_main_stack);
    }

    exit(emu_rc());

    return INT32_MAX;
}

/** @}
 */
