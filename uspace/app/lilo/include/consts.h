//
// Created by vik on 4/30/21.
//

#ifndef HELENOS_CONSTS_H
#define HELENOS_CONSTS_H

#define LINUX_O_ACCMODE         0003
#define LINUX_O_RDONLY            00
#define LINUX_O_WRONLY            01
#define LINUX_O_RDWR              02
#define LINUX_O_CREAT           0100
#define LINUX_O_EXCL            0200
#define LINUX_O_NOCTTY          0400
#define LINUX_O_TRUNC          01000
#define LINUX_O_APPEND         02000
#define LINUX_O_NONBLOCK       04000
#define LINUX_O_NDELAY       O_NONBLOCK
#define LINUX_O_SYNC        04010000
#define LINUX_O_FSYNC         O_SYNC
#define LINUX_O_ASYNC         020000
#define LINUX_O_DIRECTORY  (1 << 16)

/* line disciplines */
#define N_TTY		0
#define N_SLIP		1
#define N_MOUSE		2
#define N_PPP		3
#define N_STRIP		4
#define N_AX25		5
#define N_X25		6	/* X.25 async  */
#define N_6PACK		7
#define N_MASC		8	/* Mobitex module  */
#define N_R3964		9	/* Simatic R3964 module  */
#define N_PROFIBUS_FDL	10	/* Profibus  */
#define N_IRDA		11	/* Linux IR  */
#define N_SMSBLOCK	12	/* SMS block mode  */
#define N_HDLC		13	/* synchronous HDLC  */
#define N_SYNC_PPP	14	/* synchronous PPP  */
#define	N_HCI		15	/* Bluetooth HCI UART  */

#endif  // HELENOS_CONSTS_H
