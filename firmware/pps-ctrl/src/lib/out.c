// Text output buffer. See out.h.

#include <stdarg.h>
#include <stdbool.h>

#include "lib/out.h"

#ifdef HOST_TEST
#include <stdio.h>
#define OUT_VFORMAT vsnprintf
#else
#include "ch32fun.h"
// ch32fun mini_vsnprintf only formats into memory. It does not print.
#define OUT_VFORMAT mini_vsnprintf
#endif

#define OUT_LINE_MAX 160

static char s_ring[OUT_RING_SIZE];
static uint16_t s_head;
static uint16_t s_tail;
static uint32_t s_dropped;

void out_init( void )
{
	s_head = s_tail = 0;
	s_dropped = 0;
}

static void put_bytes( const char *s, int n )
{
	for ( int i = 0; i < n; i++ )
	{
		uint16_t next = (uint16_t)( ( s_head + 1u ) & ( OUT_RING_SIZE - 1u ) );
		if ( next == s_tail )
		{
			s_dropped += (uint32_t)( n - i );
			return;
		}
		s_ring[s_head] = s[i];
		s_head = next;
	}
}

void out_puts( const char *s )
{
	int n = 0;
	while ( s[n] )
		n++;
	put_bytes( s, n );
}

void out_printf( const char *fmt, ... )
{
	char line[OUT_LINE_MAX];
	va_list va;
	va_start( va, fmt );
	int n = OUT_VFORMAT( line, sizeof( line ), fmt, va );
	va_end( va );
	if ( n < 0 )
		return;
	if ( n > (int)sizeof( line ) - 1 )
		n = (int)sizeof( line ) - 1;
	put_bytes( line, n );
}

void out_milli( uint32_t milli, const char *unit )
{
	out_printf( "%u.%02u%s", (unsigned)( milli / 1000u ), (unsigned)( ( milli % 1000u ) / 10u ), unit );
}

int out_take( char *dst, int max )
{
	int n = 0;
	while ( n < max && s_tail != s_head )
	{
		dst[n++] = s_ring[s_tail];
		s_tail = (uint16_t)( ( s_tail + 1u ) & ( OUT_RING_SIZE - 1u ) );
	}
	return n;
}

uint32_t out_dropped( void )
{
	return s_dropped;
}
