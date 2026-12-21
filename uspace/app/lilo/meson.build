#
# Copyright (c) 2021 Vit Kabele
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions
# are met:
#
# - Redistributions of source code must retain the above copyright
#   notice, this list of conditions and the following disclaimer.
# - Redistributions in binary form must reproduce the above copyright
#   notice, this list of conditions and the following disclaimer in the
#   documentation and/or other materials provided with the distribution.
# - The name of the author may not be used to endorse or promote products
#   derived from this software without specific prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
# IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
# OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
# IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
# INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
# NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
# DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
# THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
# (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF
# THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
#

includes += include_directories('include')
deps = ['console', 'fbfont']
src = files(
        'main.c',
        'src/console.c',
        'src/emu_process.c',
        'src/emu_thread.c',
        'src/exit.c',
        'src/files.c',
        'src/futex.c',
        'src/signal.c',
        'src/syscalls.c',
        'src/tests.c',
        'src/tty.c',
        'src/syscalls/access.c',
        'src/syscalls/brk.c',
        'src/syscalls/clock.c',
        'src/syscalls/clone.c',
        'src/syscalls/dir.c',
        'src/syscalls/ioctl.c',
        'src/syscalls/mman.c',
        'src/syscalls/open.c',
        'src/syscalls/random.c',
        'src/syscalls/read.c',
        'src/syscalls/select.c',
        'src/syscalls/signal.c',
        'src/syscalls/stat.c',
        'src/syscalls/times.c',
        'src/syscalls/write.c')

link_args += [ '-Wl,-Ttext-segment=0x7FF00000' ]
c_args += [ '-mgeneral-regs-only' ]

# This seems to be no longer needed
#CONFIG_USE_SHARED_LIBS=false
