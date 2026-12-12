// Text output buffer.
//
// All text goes into a RAM ring. The main loop moves it to the SDI debug
// link (sdi.c) without a wait. If the ring is full, new text is dropped and
// counted. No function here waits for the debugger.
//
// Call these functions only from the main loop, never from an interrupt
// handler.

#ifndef OUT_H
#define OUT_H

#include <stdint.h>

#define OUT_RING_SIZE 2048u // power of 2

void out_init( void );
void out_puts( const char *s );
void out_printf( const char *fmt, ... ) __attribute__( ( format( printf, 1, 2 ) ) );

// Print a value in thousandths as "<int>.<2 digits><unit>" (for example
// 9000 mV -> "9.00V"). The third digit is cut off.
void out_milli( uint32_t milli, const char *unit );

// Take up to max bytes from the ring. Return the number of bytes.
int out_take( char *dst, int max );

// Bytes dropped because the ring was full.
uint32_t out_dropped( void );

#endif
