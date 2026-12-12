#include <fbfont/font-8x16.h>

#include "files.h"
#include "syscalls.h"
#include "tty.h"

DEFINE_LINUX_SYSCALL3(ioctl, int, fd, unsigned long, request, void*, data) {
    long ret;

    openedfile_t* file = openedfile_get_by_fd(fd);
    if (file == NULL) {
        ret = -EBADF;
        goto finish;
    }

    if (file->type != FILE_TYPE_TTY) {
        ret = -ENOTTY;
        goto finish;
    }

    ret = tty_ioctl(file->tty, request, data);

finish:
    LOG_SYSCALL(ret, "%d, %lX", fd, request);
    return ret;
}
