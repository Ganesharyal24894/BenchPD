// Terminal console: input line, command dispatch, reply text. The caps
// and status text is in report.h; the PD requests go through ctl.h.
//
// Main loop context only. The functions print into the output ring
// (out.h) and do not wait.

#ifndef CONSOLE_H
#define CONSOLE_H

#include <stdint.h>

#define CONSOLE_LINE_MAX 63

// Call after ctl_init().
void console_init( void );

// Give one received byte. A line ends with CR or LF.
void console_rx_byte( uint8_t ch );

// Run a complete line, if there is one. Call from the main loop.
void console_poll( void );

// Run one command line (also used by the host tests).
void console_exec( const char *line );

#endif
