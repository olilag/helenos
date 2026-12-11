#ifndef LILO_CONSOLE_H
#define LILO_CONSOLE_H

#include <errno.h>
#include <io/console.h>
#include <stdio.h>
#include <uchar.h>

errno_t console_reader_init(console_ctrl_t* console, FILE* ofile);

void c_get_size(unsigned short* cols, unsigned short* rows);
void c_get_pos(unsigned short* x, unsigned short* y);
void c_set_pos(unsigned short x, unsigned short y);
void c_put(unsigned short x, unsigned short y, char32_t c);
void c_clear(unsigned short x, unsigned short y, unsigned short n);
void c_scroll_up(void);

#endif
