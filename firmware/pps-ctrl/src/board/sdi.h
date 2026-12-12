// Debug terminal over the WCH-LinkE SDI link ("minichlink -T").
//
// This is the DMDATA0/DMDATA1 protocol of ch32fun _write() and
// poll_input() (firmware/ch32fun/ch32fun/ch32fun.c, near lines 1704-1826),
// without any wait:
// - ch32fun _write() waits up to FUNCONF_DEBUGPRINTF_TIMEOUT (0x100000
//   loops, "around 200 ms", ch32fun.h) for each 7 bytes when no debugger
//   reads them. With a debugger it waits for each host poll.
// - sdi_poll() never waits. If the host has not taken the last word (bit 7
//   of DMDATA0 is 1), it returns at once. With no debugger, bit 7 stays 1,
//   so the function does nothing and the text stays in the ring (or is
//   dropped when the ring is full).
//
// The firmware does not use ch32fun printf, puts, putchar or _write
// (FUNCONF_USE_DEBUGPRINTF = 0 in funconfig.h, and the Makefile checks
// the ELF symbols).

#ifndef SDI_H
#define SDI_H

#include <stdint.h>

#include "lib/text_port.h"

// Same start value as ch32fun SetupDebugPrintf().
void sdi_init( void );

// One non-blocking step: give the received key bytes to rx(), then send
// up to 7 bytes from take(). Return at once if the host has not read the
// last word or no debugger is there.
void sdi_poll( text_rx_fn rx, text_take_fn take );

#endif
