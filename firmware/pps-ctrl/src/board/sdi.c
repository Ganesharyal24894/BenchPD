// Debug terminal over SDI. See sdi.h.
//
// DMDATA0 layout (ch32fun.c comment above _write()):
//   bits 31:8  up to 3 characters
//   bit 7      1: the firmware has put a word for the host
//   bits 3:0   number of characters + 4
// DMDATA1 holds characters 4 to 7.
// The host (minichlink DefaultPollTerminal, minichlink.c near line 3167)
// reads a word only when bit 7 is 1. It then writes DMDATA0 with bit 7 = 0
// and up to 3 key bytes, with (number of keys + 4) in bits 3:0. So the host
// can send keys only after the firmware has put a word: an empty word is
// 0x84, as in ch32fun poll_input().
//
// The DMDATA registers are in the debug module (0xE0000380, 0xE0000384,
// ch32x03xhw.h). This file does not touch the SDI pins PC18/PC19 or
// AFIO_PCFR1.

#include "ch32fun.h"

#include "app/console.h"
#include "lib/out.h"
#include "board/sdi.h"

void sdi_init( void )
{
	// ch32fun.c SetupDebugPrintf(): clear DMDATA1, put the start word 0x80.
	*DMDATA1 = 0x00;
	*DMDATA0 = 0x80;
}

void sdi_poll( void )
{
	uint32_t v = *DMDATA0;
	if ( v & 0x80u )
		return; // the host has not read the last word, or no debugger

	// Key bytes from the host (ch32fun.c internal_handle_input()).
	int n = (int)( v & 0x3Fu ) - 4;
	if ( n > 0 && n <= 3 )
		for ( int i = 0; i < n; i++ )
			console_rx_byte( (uint8_t)( v >> ( 8 * ( i + 1 ) ) ) );

	char b[7];
	int k = out_take( b, 7 );
	if ( k == 0 )
	{
		*DMDATA0 = 0x84u; // empty word: the host can send keys
		return;
	}
	uint32_t w1 = 0;
	for ( int i = 3; i < k; i++ )
		w1 |= (uint32_t)(uint8_t)b[i] << ( 8 * ( i - 3 ) );
	uint32_t w0 = 0x80u | (uint32_t)( k + 4 );
	for ( int i = 0; i < k && i < 3; i++ )
		w0 |= (uint32_t)(uint8_t)b[i] << ( 8 * ( i + 1 ) );
	*DMDATA1 = w1;
	*DMDATA0 = w0; // last: bit 7 tells the host that the word is ready
}
