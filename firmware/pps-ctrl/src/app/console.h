// Terminal console: input line, command execution, status text.
//
// Main loop context only. The functions print into the output ring
// (out.h) and do not wait.

#ifndef CONSOLE_H
#define CONSOLE_H

#include <stdint.h>

#include "pd/pd_policy.h"

#define CONSOLE_LINE_MAX 63

// resetFlags: RCC_RSTSCKR at boot (RM section 3.4.8, plan.md F7).
void console_init( pe_t *pe, uint32_t resetFlags );

// Give one received byte. A line ends with CR or LF.
void console_rx_byte( uint8_t ch );

// Run a complete line, if there is one. Call from the main loop.
void console_poll( void );

// Run one command line (also used by the host tests).
void console_exec( const char *line );

void console_print_caps( void );
void console_print_status( void );

#endif
